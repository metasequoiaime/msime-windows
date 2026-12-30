#!/usr/bin/env python3
"""在真实应用里测试已安装的输入法，并用非视觉的方式核对候选。发版前运行，说明见 docs/development/release-testing.md。

  python scripts/test-apps.py --run                        默认应用；会占用键盘焦点，先征得用户同意
  python scripts/test-apps.py --run --apps edit,chrome     只测这些应用
  python scripts/test-apps.py --run --cases SP-,WB-01      只跑这些用例（前缀匹配）
  python scripts/test-apps.py --run --full                 每个应用都跑全部用例
  python scripts/test-apps.py --run --dictionaries <目录>   用构建出来的词库，不用安装目录里可能学过词的那份
  python scripts/test-apps.py --list                       列出应用和用例
  python scripts/test-apps.py --self-check                 检查用例与文档一致，不碰系统（CI 用）
  python scripts/test-apps.py --restore                    上次异常中断后，恢复输入法

脚本把已安装的 Server 换到临时数据目录上运行，不读写真实的配置、词库和统计；结束后恢复。
只驱动自己打开的窗口。前台一旦被别的窗口占用就整轮停下。聊天软件一律不测。
"""
import argparse
import ctypes
import http.server
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / 'tests/app'))
import cases as catalog  # noqa: E402

CASES, FOCUS_CASES, WINDOW_CASE = catalog.CASES, catalog.FOCUS_CASES, catalog.WINDOW_CASE
DOC = REPO / 'docs/development/release-testing.md'
FACTORY = REPO / 'installer/default_config/config.default.toml'
DATA_VARIABLE = 'METASEQUOIA_IME_DATA_DIR'
WORK_PREFIX = 'msime-app-test-'
ime = None  # tests/app/ime.py，只能在 Windows 上加载，见 main()

# 与出厂配置不同的地方：关掉联网和会改变候选顺序的功能，让结果可重复。
BASELINE = {
    'general.cloud_candidates': False, 'general.floating_toolbar': False, 'frequency_adjustment.mode': 'disabled',
    'frequency_adjustment.japanese_mode': 'disabled', 'input.enter_learns_english_word': False,
}
# 从安装目录复制的内容。用户的配置、用户词库、统计、剪贴板历史不在其中。
DATA_DIRECTORIES = ('assets', 'helpcodes', 'radical', 'shuangpin', 'skins')
DATA_FILES = ('msime.db', 'msime.db-wal', 'english.db', 'english.db-wal', 'others.db', 'others.db-wal', 'msime-zhuyin.db',
              'dict_japanese.dat', 'dict_pinyin.dat', 'pinyin.txt', 'sentence-model.safetensors', 'dictionary-manifest.json')


def wait_until(condition, seconds, step=0.05):
    end = time.monotonic() + seconds
    while True:
        value = condition()
        if value or time.monotonic() > end:
            return value
        time.sleep(step)


def set_config(text, values):
    """只替换已有的键；键不存在说明配置改名了，直接报错。"""
    for name, value in values.items():
        section, key = name.split('.')
        pattern = re.compile(r'(^\[%s\]\n(?:(?!\[).*\n)*?%s\s*=\s*)("[^"\n]*"|[^\s#]+)' % (section, key), re.M)
        literal = json.dumps(value, ensure_ascii=False)
        text, count = pattern.subn(lambda m: m.group(1) + literal, text, count=1)
        if count != 1:
            raise SystemExit(f'出厂配置里没有 {name}')
    return text


def app_path(name):
    import winreg
    for root in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            path = winreg.QueryValue(root, rf'SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\{name}').strip('"')
            if pathlib.Path(path).is_file():
                return path
        except OSError:
            pass
    return None


# ---------------------------------------------------------------- 应用

class Host:
    name = title = ''
    process = hwnd = None

    def __init__(self, work):
        self.dir = work / self.name
        self.dir.mkdir()
        self.marker = f'{WORK_PREFIX}{self.name}-{os.getpid()}'  # 窗口标题里带着它，不会认错窗口

    @classmethod
    def path(cls):
        return None

    @classmethod
    def version(cls):
        out = subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-Item -LiteralPath $env:TARGET).VersionInfo.ProductVersion'],
                             capture_output=True, text=True, env={**os.environ, 'TARGET': cls.path()})
        return out.stdout.strip() or '?'

    def spawn(self, *args, flags=0):
        env = {k: v for k, v in os.environ.items() if not k.startswith(('ELECTRON_', 'VSCODE_'))}
        self.process = subprocess.Popen([str(arg) for arg in args], env=env, cwd=self.dir, creationflags=flags,
                                        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def ready(self, seconds=30):
        def find():
            return next((h for h in ime.windows() if self.marker in ime.text_of(ime.user32.GetWindowTextW, h)), None)

        self.hwnd = wait_until(find, seconds, 0.2)
        if not self.hwnd:
            raise ime.Blocked(f'{self.title} 没有出现窗口')

    def focus(self):
        ime.activate(self.hwnd)

    def keys(self, text):
        ime.press(self.hwnd, text)

    def finish(self):
        """读取结果之前要做的事，终端需要回车把这一行交出来。"""

    def close(self):
        if self.hwnd:
            ime.user32.PostMessageW(self.hwnd, 0x0010, 0, 0)  # WM_CLOSE
            wait_until(lambda: not ime.user32.IsWindow(self.hwnd), 5)
        if self.process and self.process.poll() is None:
            subprocess.run(['taskkill', '/T', '/F', '/PID', str(self.process.pid)], capture_output=True)


class Edit(Host):
    """传统 Win32 EDIT 控件。"""
    name, title, folder = 'edit', 'Win32 编辑框（64 位）', 'System32'
    FORM = '''Add-Type -AssemblyName System.Windows.Forms
$form = New-Object Windows.Forms.Form; $form.Text = $args[0]; $form.Width = 900; $form.Height = 500
$box = New-Object Windows.Forms.TextBox; $box.Multiline = $true; $box.AcceptsTab = $true; $box.Dock = 'Fill'
$form.Controls.Add($box); [Windows.Forms.Application]::Run($form)
'''

    @classmethod
    def path(cls):
        path = pathlib.Path(os.environ['SystemRoot'], cls.folder, r'WindowsPowerShell\v1.0\powershell.exe')
        return str(path) if path.is_file() else None

    def start(self):
        script = self.dir / 'form.ps1'
        script.write_text(self.FORM, encoding='utf-8')
        self.spawn(self.path(), '-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass', '-File', script, self.marker,
                   flags=subprocess.CREATE_NO_WINDOW)
        self.ready()

    def clear(self):
        self.keys('<esc>')
        ime.settled(lambda state: not state['visible'], 1)
        ime.clear_text(self.hwnd)

    def read(self):
        return ime.window_text(self.hwnd).replace('\r\n', '\n')


class Edit32(Edit):
    name, title, folder = 'edit32', 'Win32 编辑框（32 位）', 'SysWOW64'


class Web(Host):
    PAGE = '''<!doctype html><meta charset=utf-8><title>%s</title>
<textarea id=t autofocus spellcheck=false style="font:20px sans-serif;width:90%%;height:300px"></textarea><script>
let seen='',t=document.getElementById('t');async function tick(){try{let r=await fetch('/',{method:'POST',
body:JSON.stringify([seen,document.hasFocus()&&document.activeElement===t,t.value])});let n=await r.text();
if(n!==seen){t.value='';t.focus();seen=n}}catch(e){}setTimeout(tick,30)}tick()</script>'''

    def start(self):
        host = self
        self.token, self.state = '1', ('', False, '')

        class Handler(http.server.BaseHTTPRequestHandler):
            def reply(self, body, kind):
                self.send_response(200)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                self.reply((host.PAGE % host.marker).encode(), 'text/html; charset=utf-8')

            def do_POST(self):
                host.state = tuple(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
                self.reply(host.token.encode(), 'text/plain')

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.launch(f'http://127.0.0.1:{self.server.server_port}/')
        self.ready()
        if not wait_until(lambda: self.state[0], 20):
            raise ime.Blocked('测试网页没有加载')

    def clear(self):
        self.keys('<esc>')
        self.token = str(int(self.token) + 1)
        if not wait_until(lambda: self.state[0] == self.token and self.state[2] == '' and self.state[1], 3):
            raise ime.Blocked('测试网页没有焦点')

    def read(self):
        return self.state[2]

    def close(self):
        super().close()
        if hasattr(self, 'server'):
            self.server.shutdown()


class Chrome(Web):
    name, title, program = 'chrome', 'Chrome', 'chrome.exe'

    @classmethod
    def path(cls):
        return app_path(cls.program)

    def launch(self, url):
        self.spawn(self.path(), f'--user-data-dir={self.dir}/profile', '--no-first-run', '--no-default-browser-check',
                   '--disable-sync', '--no-proxy-server', '--new-window', url)


class Edge(Chrome):
    name, title, program = 'edge', 'Edge', 'msedge.exe'


class Firefox(Chrome):
    name, title, program = 'firefox', 'Firefox', 'firefox.exe'

    def launch(self, url):
        profile = self.dir / 'profile'
        profile.mkdir()
        (profile / 'user.js').write_text(''.join(f'user_pref({json.dumps(k)}, {json.dumps(v)});\n' for k, v in {
            'browser.aboutwelcome.enabled': False, 'browser.shell.checkDefaultBrowser': False, 'network.proxy.type': 0,
            'datareporting.policy.dataSubmissionEnabled': False, 'termsofuse.bypassNotification': True,
            'startup.homepage_welcome_url': '', 'browser.startup.homepage_override.mstone': 'ignore'}.items()))
        self.spawn(self.path(), '-no-remote', '-profile', profile, url)


class VSCode(Host):
    name, title = 'vscode', 'VS Code'

    @classmethod
    def path(cls):
        roots = (os.environ['LOCALAPPDATA'] + r'\Programs', os.environ['ProgramFiles'])
        return next((p for p in (rf'{root}\Microsoft VS Code\Code.exe' for root in roots) if os.path.isfile(p)), None)

    def start(self):
        settings = self.dir / 'data/User/settings.json'
        settings.parent.mkdir(parents=True)
        settings.write_text(json.dumps({
            'files.autoSave': 'afterDelay', 'files.autoSaveDelay': 50, 'editor.autoClosingBrackets': 'never',
            'editor.autoClosingQuotes': 'never', 'editor.quickSuggestions': False, 'editor.wordBasedSuggestions': 'off',
            'editor.unicodeHighlight.ambiguousCharacters': False, 'security.workspace.trust.enabled': False,
            'workbench.startupEditor': 'none', 'update.mode': 'none', 'telemetry.telemetryLevel': 'off',
            'chat.disableAIFeatures': True, 'http.proxySupport': 'off'}))
        self.file = self.dir / f'{self.marker}.txt'
        self.file.write_text('')
        self.spawn(self.path(), f'--user-data-dir={self.dir}/data', f'--extensions-dir={self.dir}/extensions',
                   '--disable-extensions', '--skip-welcome', '--skip-release-notes', self.file)
        self.ready()
        time.sleep(4)

    def clear(self):
        self.keys('<esc><ctrl+a><backspace>')
        if not wait_until(lambda: self.read() == '', 3):
            raise ime.Blocked('清空文本失败')

    def read(self):
        return self.file.read_text(encoding='utf-8')


class Terminal(Host):
    """终端里跑一个逐行读入的小程序，按行读回。"""
    name, title = 'terminal', 'Windows Terminal'
    READER = '''import ctypes, sys
ctypes.windll.kernel32.SetConsoleTitleW(sys.argv[1])
with open(sys.argv[2], 'a', encoding='utf-8', errors='replace', newline='') as out:
    for line in sys.stdin:
        out.write(line)
        out.flush()
'''

    @classmethod
    def path(cls):
        return shutil.which('wt.exe')

    @classmethod
    def version(cls):
        out = subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-AppxPackage Microsoft.WindowsTerminal).Version'],
                             capture_output=True, text=True)
        return out.stdout.strip() or '?'

    def start(self):
        self.out, reader = self.dir / 'out.txt', self.dir / 'reader.py'
        self.out.write_text('')
        reader.write_text(self.READER, encoding='utf-8')
        self.lines = 0
        self.launch(sys.executable, '-I', reader, self.marker, self.out)
        self.ready()

    def launch(self, *command):
        self.spawn(self.path(), '-w', 'new', 'new-tab', '--title', self.marker, '--suppressApplicationTitle', *command)

    def content(self):
        return self.out.read_text(encoding='utf-8').split('\n')

    def clear(self):
        self.keys('<esc>')
        ime.settled(lambda state: not state['visible'], 1)
        self.keys('<esc><enter>')
        time.sleep(0.15)
        self.lines = len(self.content()) - 1

    def finish(self):
        time.sleep(0.3)
        self.keys('<enter>')

    def read(self):
        return '\n'.join(self.content()[self.lines:-1])


class Conhost(Terminal):
    name, title = 'conhost', '控制台窗口（conhost）'

    @classmethod
    def path(cls):
        return shutil.which('conhost.exe')

    version = classmethod(Host.version.__func__)

    def launch(self, *command):
        self.spawn(self.path(), *command)


HOSTS = {host.name: host for host in (Edit, Chrome, Terminal, VSCode, Edge, Firefox, Conhost, Edit32)}


# ---------------------------------------------------------------- 输入法

def environment(value=None, delete=False):
    """读写当前用户的持久环境变量。uiAccess 的 Server 由系统服务拉起，继承不到本进程的环境，只认这里。"""
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, 'Environment', 0, winreg.KEY_READ | winreg.KEY_WRITE) as key:
        if value is not None:
            winreg.SetValueEx(key, DATA_VARIABLE, 0, winreg.REG_SZ, str(value))
        elif delete:
            try:
                winreg.DeleteValue(key, DATA_VARIABLE)
            except FileNotFoundError:
                pass
        else:
            try:
                return winreg.QueryValueEx(key, DATA_VARIABLE)[0]
            except FileNotFoundError:
                return None


def server_pids(name='MetasequoiaImeServer.exe'):
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {name}', '/FO', 'CSV', '/NH'], capture_output=True, text=True).stdout
    return {int(pid) for pid in re.findall(r'^"[^"]+","(\d+)"', out, re.M)}


def stop_server():
    """先停守护进程，否则它会把 Server 再拉起来。返回之前是否在运行。"""
    running = bool(server_pids())
    for name in ('MetasequoiaImeWatchdog.exe', 'MetasequoiaImeServer.exe'):
        subprocess.run(['taskkill', '/F', '/IM', name], capture_output=True)
        if not wait_until(lambda: not server_pids(name), 8):
            raise SystemExit(f'{name} 停不下来，没有继续')
    return running


def launch(path, *args):
    ctypes.windll.shell32.ShellExecuteW(None, 'open', str(path), ' '.join(args) or None, str(pathlib.Path(path).parent), 4)


def restore(running=True):
    if WORK_PREFIX in (environment() or ''):
        environment(delete=True)
    stop_server()
    server = pathlib.Path(ime.installed()['ServerPath'])
    if running:
        launch(server.with_name('MetasequoiaImeWatchdog.exe'))
        if not wait_until(server_pids, 30):
            print('守护进程没有把 Server 拉起来，请重启输入法或重新登录')


class InputMethod:
    """让已安装的 Server 改用临时数据目录；restore() 换回来。"""

    def __init__(self, work, dictionaries):
        info = ime.installed()
        if not info.get('ServerPath') or not pathlib.Path(info['ServerPath']).is_file():
            raise SystemExit('没有安装水杉')
        if environment() is not None:
            raise SystemExit(f'用户环境变量里已有 {DATA_VARIABLE}，先处理它；如果是上次测试留下的，运行 --restore')
        self.server, self.version = pathlib.Path(info['ServerPath']), info.get('VersionDir', '?')
        self.source = pathlib.Path(os.environ.get(DATA_VARIABLE) or info.get('DataDir') or
                                   os.environ['LOCALAPPDATA'] + r'\metasequoiaime')
        self.data, self.dictionaries, self.current, self.pid = work / 'data', dictionaries, None, None
        self.profile = ime.active_profile()

    def start(self):
        self.running = stop_server()
        self.data.mkdir()
        for name in DATA_DIRECTORIES:
            if (self.source / name).is_dir():
                shutil.copytree(self.source / name, self.data / name)
        for name in DATA_FILES:
            if (self.source / name).is_file():
                shutil.copy2(self.source / name, self.data / name)
        if self.dictionaries:
            for path in self.dictionaries.iterdir():
                if path.is_file():
                    (self.data / (path.name + '-wal')).unlink(missing_ok=True)
                    shutil.copy2(path, self.data / path.name)
        self.factory = (self.source / 'config.default.toml').read_text(encoding='utf-8')
        self.write({})
        environment(self.data)
        os.environ[DATA_VARIABLE] = str(self.data)  # 测试应用里的 DLL 从自己的环境读
        launch(self.server, '--watchdog-managed')
        wait_until(server_pids, 15)
        self.pid = server_pids()
        if not wait_until(self.answers, 30, 0.3):
            ime.state()  # 抛出具体原因
        if not self.uses_test_data():
            raise SystemExit('Server 没有用临时数据目录，停止测试，避免写进真实词库')
        ime.activate_profile(ime.msime_profile())
        if not wait_until(lambda: ime.is_msime(ime.active_profile()), 3):
            raise SystemExit('切不到水杉，请手动切换后重试')

    @staticmethod
    def answers():
        try:
            return ime.state()
        except ime.Blocked:
            return None

    def uses_test_data(self):
        """SQLite 打开的文件不能改名；改得动说明 Server 用的是别处的词库。"""
        database, moved = self.data / 'msime.db', self.data / 'msime.db.probe'

        def held():
            try:
                database.rename(moved)
            except PermissionError:
                return True
            moved.rename(database)
            return False

        return wait_until(held, 20, 0.5)

    def write(self, values):
        temporary = self.data / 'config.toml.tmp'
        temporary.write_text(set_config(self.factory, {**BASELINE, **values}), encoding='utf-8')
        temporary.replace(self.data / 'config.toml')

    def configure(self, values):
        if values == self.current:
            return
        self.write(values)
        # 与设置窗口一样：写完文件再发通知，标点、翻页键这些推给前端的开关才会生效。
        ime.notify('InputSchemeChanged')
        ime.notify('ConfigChanged')
        self.current = values
        time.sleep(1)

    def check(self):
        if server_pids() != self.pid:
            raise SystemExit('Server 已退出或被替换，后面的结果不可信，停止测试')

    def restore(self):
        os.environ.pop(DATA_VARIABLE, None)
        try:
            ime.activate_profile(self.profile)
        except OSError:
            pass
        restore(self.running)


# ---------------------------------------------------------------- 执行

def show(expect, seen=()):
    if hasattr(expect, 'pattern'):
        return f'/{expect.pattern}/'
    if isinstance(expect, catalog.Picked) and not seen:
        return '所选的候选'
    return catalog.expected_text(expect, seen)


def describe(state):
    words = ' '.join(f"{'*' if i == state['selected'] else ''}{i + 1}.{c['text']}" for i, c in enumerate(state['candidates']))
    return f"输入串 {state['raw']!r}，第 {state['page'] + 1} 页候选 [{words}]，{'显示' if state['visible'] else '隐藏'}"


def require_foreground(host):
    if ime.foreground() != host.hwnd:
        raise ime.FocusLost('前台窗口不是测试窗口')


def reset(host, method):
    """用例失败后可能停在英文、全角或英文候选状态，先回到初始状态再测下一个。"""
    method.current = None
    method.configure({})
    host.keys('<esc>')
    for key, wrong in (('<shift>', lambda s: (s['mode'] or {}).get('ime_open') is False),
                       ('<ctrl+shift+e>', lambda s: s['english_candidates']),
                       ('<ctrl+shift+space>', lambda s: (s['mode'] or {}).get('full_width')),
                       ('<ctrl+.>', lambda s: (s['mode'] or {}).get('native_punctuation') is False)):
        if wrong(ime.settled()[0]):
            host.keys(key)
    host.clear()


def type_once(host, case):
    """返回 (是否通过, 期望, 实际)。"""
    require_foreground(host)
    host.clear()
    seen = []
    for step in case.steps:
        if isinstance(step, str):
            host.keys(step)
            continue
        state, ok = ime.settled(lambda now: step.test(now, seen))
        if not ok:
            return False, step.about, describe(state)
        seen.append(state)
    host.finish()
    wait_until(lambda: catalog.matches(case.expect, host.read(), seen), 1.5)
    time.sleep(0.1)  # 多上屏的内容会晚一点到
    text = host.read()
    return catalog.matches(case.expect, text, seen), show(case.expect, seen), text


def run_case(host, method, case):
    method.configure(case.config)
    ok, expect, actual = type_once(host, case)
    if ok:
        return 'PASS', expect, actual
    reset(host, method)
    method.configure(case.config)
    again = type_once(host, case)[0]
    reset(host, method)
    # 第二次才对的不算通过：偶发问题要写进报告。
    return ('FLAKY' if again else 'FAIL'), expect, actual


def run_window_case(host, method):
    method.configure({})
    require_foreground(host)
    host.clear()
    host.keys('nihao')
    state, shown = ime.settled(lambda now: now['visible'])
    rect, window = ime.candidate_rect(), ime.rect_of(host.hwnd)
    host.keys('<esc>')
    gone = ime.settled(lambda now: not now['visible'])[1]
    if not shown or not rect:
        return 'FAIL', '候选窗显示', describe(state)
    near = rect[0] < window[2] + 60 and rect[2] > window[0] - 60 and rect[1] < window[3] + 60 and rect[3] > window[1] - 60
    detail = f'候选窗 {rect}，应用窗口 {window}' + ('' if near else '，离得太远') + ('' if gone else '，取消后没有消失')
    return ('PASS' if near and gone else 'FAIL'), '', detail


def run_focus_cases(first, second, method):
    method.configure({})

    def clear():
        for host in (first, second):
            host.focus()
            host.clear()
        first.focus()

    clear()
    first.keys('nihao')
    ime.settled(lambda now: now['raw'] == 'nihao')
    second.focus()
    carried = ime.settled(lambda now: not now['visible'])[0]
    second.keys('zhongguo')
    state = ime.settled(lambda now: now['raw'] == 'zhongguo')[0]
    second.keys('<space>')
    second.finish()
    wait_until(lambda: second.read() == '中国', 1.5)
    ok = second.read() == '中国' and not carried['visible'] and state['raw'] == 'zhongguo'
    yield 'FO-01', 'PASS' if ok else 'FAIL', '中国', f'{second.read()}；切过去时{describe(carried)}'

    clear()
    first.keys('<shift>')
    second.focus()
    second_open = ime.settled(lambda now: (now['mode'] or {}).get('ime_open') is True)[1]
    second.keys('nihao')
    ime.settled(lambda now: now['raw'] == 'nihao')
    second.keys('<space>')
    second.finish()
    first.focus()
    first_closed = ime.settled(lambda now: (now['mode'] or {}).get('ime_open') is False)[1]
    first.keys('abc')
    first.finish()
    wait_until(lambda: second.read() == '你好' and first.read() == 'abc', 1.5)
    text = f'{first.read()} / {second.read()}'
    first.keys('<shift>')
    yield 'FO-02', 'PASS' if text == 'abc / 你好' and second_open and first_closed else 'FAIL', 'abc / 你好', text


def write_report(output, results, method, hosts):
    count = {status: sum(r['status'] == status for r in results) for status in ('PASS', 'FAIL', 'FLAKY', 'BLOCKED')}
    commit = subprocess.run(['git', '-C', str(REPO), 'describe', '--always', '--dirty'], capture_output=True, text=True).stdout.strip()
    source = method.dictionaries or f'{method.source}（可能带有这台电脑学过的词）'
    lines = ['# 真实应用测试结果', '', f'- 时间：{time.strftime("%Y-%m-%d %H:%M")}',
             f'- 已安装的版本：{method.version}（用例来自仓库 {commit}）', f'- 词库：{source}',
             f'- 系统：Windows {sys.getwindowsversion().build}', '- 应用：' + '，'.join(f'{h.title} {h.version()}' for h in hosts),
             '- 合计：' + '，'.join(f'{k} {v}' for k, v in count.items()), '',
             '| 应用 | 编号 | 用例 | 结果 | 期望 | 实际 |', '|---|---|---|---|---|---|']
    clean = lambda text: str(text).replace('|', '\\|').replace('\n', '⏎')
    order = {'FAIL': 0, 'FLAKY': 1, 'BLOCKED': 2, 'PASS': 3}
    lines += [f"| {r['host']} | {r['id']} | {clean(r['title'])} | {r['status']} | {clean(r['expect'])} | {clean(r['actual'])} |"
              for r in sorted(results, key=lambda r: order[r['status']])]
    (output / 'report.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    (output / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf-8')
    return count


def self_check():
    ids = [case.id for case in CASES] + [*FOCUS_CASES, WINDOW_CASE[0]]
    problems = [f'编号重复：{i}' for i in sorted({i for i in ids if ids.count(i) > 1})]
    rows = re.findall(r'^\| ([A-Z]{2}-\d{2}) \| ([^|]+) \|', DOC.read_text(encoding='utf-8'), re.M)
    everything = [id for id, _ in rows]
    problems += [f'文档编号重复：{i}' for i in sorted({i for i in everything if everything.count(i) > 1})]
    documented = {id: '每个应用' in how for id, how in rows if how.startswith('自动')}
    problems += [f'文档缺少自动用例 {i}' for i in sorted(set(ids) - set(documented))]
    problems += [f'文档里的自动用例 {i} 没有实现' for i in sorted(set(documented) - set(ids))]
    problems += [f'{case.id} 的「每个应用」与文档不一致' for case in CASES if documented.get(case.id, case.core) != case.core]
    factory = FACTORY.read_text(encoding='utf-8')
    for case in CASES:
        set_config(factory, {**BASELINE, **case.config})
        checks = sum(isinstance(step, catalog.Check) for step in case.steps)
        if isinstance(case.expect, catalog.Picked) and not checks:
            problems.append(f'{case.id} 用了 picked，但之前没有检查候选')
        if os.name == 'nt':
            for step in case.steps:
                if isinstance(step, str):
                    ime.parse(step)
    print('\n'.join(problems) or f'{len(ids)} 个自动用例与文档一致')
    return 1 if problems else 0


def main():
    global ime
    sys.stdout.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--apps', default=','.join(HOSTS))
    parser.add_argument('--cases', default='')
    parser.add_argument('--dictionaries', type=pathlib.Path)
    for flag in ('--run', '--full', '--list', '--self-check', '--restore'):
        parser.add_argument(flag, action='store_true')
    args = parser.parse_args()
    if os.name == 'nt':
        import ime as driver
        ime = driver
    if args.self_check:
        return self_check()
    if args.list:
        print('应用：' + '，'.join(f'{h.name}（{h.title}）' for h in HOSTS.values()))
        for case in CASES:
            print(case.id, '每个应用' if case.core else '首个应用', case.title, sep='\t')
        return 0
    if os.name != 'nt':
        raise SystemExit('只能在 Windows 上测')
    if args.restore:
        restore()
        return 0
    if not args.run:
        raise SystemExit('测试会占用键盘焦点，并暂时重启输入法。先征得用户同意，再加 --run。用法见 --help')
    if ctypes.windll.shell32.IsUserAnAdmin():
        raise SystemExit('不要用管理员身份运行：打开的应用会带管理员权限，和用户平时的情况不同')
    if ime.user32.GetKeyState(0x14) & 1:
        raise SystemExit('Caps Lock 开着，先关掉')
    unknown = set(args.apps.split(',')) - set(HOSTS)
    if unknown:
        raise SystemExit(f'不认识的应用：{unknown}')
    if args.dictionaries and not (args.dictionaries / 'msime.db').is_file():
        raise SystemExit(f'{args.dictionaries} 里没有 msime.db')
    chosen = [HOSTS[name] for name in args.apps.split(',') if HOSTS[name].path()]
    prefixes = tuple(filter(None, args.cases.split(',')))
    selected = [case for case in CASES if not prefixes or case.id.startswith(prefixes)]
    if not chosen:
        raise SystemExit('没有可测的应用')
    for name in args.apps.split(','):
        if HOSTS[name] not in chosen:
            print(f'没有安装 {HOSTS[name].title}，跳过')

    output = pathlib.Path(tempfile.gettempdir(), 'msime-app-test-reports', time.strftime('%Y%m%d-%H%M%S'))
    output.mkdir(parents=True)
    work = pathlib.Path(tempfile.mkdtemp(prefix=WORK_PREFIX))
    ime.kernel32.SetThreadExecutionState(0x80000003)  # 测试期间不熄屏、不睡眠
    method = InputMethod(work, args.dictionaries)
    results, hosts, started = [], [], False

    def record(host, id, title, status, expect, actual):
        results.append(dict(host=host, id=id, title=title, status=status, expect=expect, actual=actual))
        print(f'{status:8}{host}  {id}  {title}' + ('' if status == 'PASS' else f'\n        期望 {expect}\n        实际 {actual}'), flush=True)

    try:
        started = True
        method.start()
        for kind in chosen:
            host = kind(work)
            cases = [c for c in selected if (args.full or c.core or kind is chosen[0]) and host.name not in c.skip]
            cases.sort(key=lambda c: json.dumps(c.config, sort_keys=True))  # 相同配置的放在一起，少等几次重新加载
            hosts.append(host)
            try:
                host.start()
                host.focus()
                time.sleep(0.5)
                method.configure({})
                host.keys('a')
                if not ime.settled(lambda now: now['raw'] == 'a', 5)[1]:
                    raise ime.Blocked('按键没有进水杉：当前输入法不对，或这个应用没有加载水杉')
                reset(host, method)
            except ime.FocusLost:
                raise
            except ime.Blocked as error:
                record(host.title, '-', '启动', 'BLOCKED', '', str(error))
                hosts.remove(host)
                host.close()
                continue
            print(f'{host.title}：{ime.loaded_dll(host.hwnd) or "读不到加载的 DLL"}', flush=True)
            jobs = [] if prefixes and not WINDOW_CASE[0].startswith(prefixes) else [(*WINDOW_CASE, lambda: run_window_case(host, method))]
            jobs += [(case.id, case.title, lambda case=case: run_case(host, method, case)) for case in cases]
            for id, title, job in jobs:
                method.check()
                try:
                    record(host.title, id, title, *job())
                except ime.FocusLost:
                    raise
                except ime.Blocked as error:
                    record(host.title, id, title, 'BLOCKED', '', str(error))
            if len(hosts) > 2:
                hosts.pop(1).close()  # 留第一个和最近一个给焦点切换用例
        if len(hosts) > 1 and (not prefixes or 'FO-01'.startswith(prefixes)):
            for id, status, expect, text in run_focus_cases(hosts[0], hosts[-1], method):
                record(f'{hosts[0].title}+{hosts[-1].title}', id, FOCUS_CASES[id], status, expect, text)
    except ime.FocusLost as error:
        record('-', '-', '中断', 'BLOCKED', '', f'{error}，后面的都没有测')
    finally:
        try:
            for host in hosts:
                host.close()
        finally:
            if started:
                method.restore()
        if results:
            count = write_report(output, results, method, chosen)
            print(f'\n{count}\n报告：{output}\\report.md')
        shutil.rmtree(work, ignore_errors=True)
    return 0 if results and all(r['status'] == 'PASS' for r in results) else 1


if __name__ == '__main__':
    sys.exit(main())
