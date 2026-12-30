#!/usr/bin/env python3
"""在真实应用里驱动输入法：发键、读回文字，并从 Server 读当前候选，不靠截图。

  python tests/app/ime.py state                当前候选、高亮、输入串、中英文状态（JSON）
  python tests/app/ime.py windows              可见的顶层窗口：句柄、进程、标题
  python tests/app/ime.py keys <句柄> <按键串>  向前台窗口发键，发完打印稳定后的候选
  python tests/app/ime.py text <句柄>          用 WM_GETTEXT 读窗口里焦点控件的文字（传统控件可用）
  python tests/app/ime.py activate <句柄>      把窗口切到前台
  python tests/app/ime.py dll <句柄>           目标进程加载的水杉 DLL
  python tests/app/ime.py profile [msime]      当前输入法；带 msime 时切到水杉

按键串：普通字符直接写，其余用尖括号，如 'nihao<space>'、'<ctrl+shift+e>'、'<shift>'、'<num1>'、'<lt>'。
只用 SendInput 发虚拟键码和扫描码，按键会经过输入法。每发一键都核对前台窗口，不是目标就停。
聊天软件和带反作弊的游戏一律拒绝，规矩见根 AGENTS.md「在实际软件里实测」。
"""
import ctypes
import json
import pathlib
import sys
import time
import winreg
from ctypes import wintypes as w

user32 = ctypes.WinDLL('user32', use_last_error=True)
kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)
ole32 = ctypes.OleDLL('ole32')

user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # 窗口坐标按物理像素

AUX_PIPE = r'\\.\pipe\FanyImeAuxNamedPipe'  # engine/contracts/windows_ipc.h
REPLY_BYTES = 64 * 1024
CANDIDATE_WINDOW = ('metasequoiaime_windows', 'metaseuqoiaimecandwnd')  # server/src/window/ime_windows_internal.h
FORBIDDEN = {'wechat.exe', 'weixin.exe', 'wechatappex.exe', 'qq.exe', 'qqnt.exe', 'tim.exe', 'wxwork.exe',
             'dingtalk.exe', 'feishu.exe', 'lark.exe', 'cs2.exe', 'dota2.exe', 'valorant.exe',
             'leagueclient.exe', 'league of legends.exe'}


class Blocked(Exception):
    """环境问题（应用没启动、窗口没有焦点），不能算输入法的错。"""


class FocusLost(Blocked):
    """前台被别的窗口占了：用户可能在用电脑，整轮停下，不抢回来。"""


def prototype(function, result, *arguments):
    function.restype, function.argtypes = result, arguments


ENUM_WINDOWS = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
prototype(user32.GetForegroundWindow, w.HWND)
prototype(user32.GetAncestor, w.HWND, w.HWND, w.UINT)
prototype(user32.EnumWindows, w.BOOL, ENUM_WINDOWS, w.LPARAM)
prototype(user32.EnumChildWindows, w.BOOL, w.HWND, ENUM_WINDOWS, w.LPARAM)
prototype(user32.IsWindow, w.BOOL, w.HWND)
prototype(user32.IsWindowVisible, w.BOOL, w.HWND)
prototype(user32.GetWindowTextW, ctypes.c_int, w.HWND, w.LPWSTR, ctypes.c_int)
prototype(user32.GetClassNameW, ctypes.c_int, w.HWND, w.LPWSTR, ctypes.c_int)
prototype(user32.FindWindowW, w.HWND, w.LPCWSTR, w.LPCWSTR)
prototype(user32.GetWindowRect, w.BOOL, w.HWND, ctypes.POINTER(w.RECT))
prototype(user32.GetWindowThreadProcessId, w.DWORD, w.HWND, ctypes.POINTER(w.DWORD))
prototype(user32.SetForegroundWindow, w.BOOL, w.HWND)
prototype(user32.PostMessageW, w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
prototype(user32.SendMessageTimeoutW, w.LPARAM, w.HWND, w.UINT, w.WPARAM, ctypes.c_void_p, w.UINT, w.UINT,
          ctypes.POINTER(ctypes.c_size_t))
prototype(user32.MapVirtualKeyW, w.UINT, w.UINT, w.UINT)
prototype(kernel32.OpenProcess, w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
prototype(kernel32.CloseHandle, w.BOOL, w.HANDLE)
prototype(kernel32.QueryFullProcessImageNameW, w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, ctypes.POINTER(w.DWORD))
prototype(kernel32.CallNamedPipeW, w.BOOL, w.LPCWSTR, w.LPVOID, w.DWORD, w.LPVOID, w.DWORD,
          ctypes.POINTER(w.DWORD), w.DWORD)
prototype(kernel32.CreateFileW, w.HANDLE, w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE)
prototype(kernel32.WriteFile, w.BOOL, w.HANDLE, w.LPCVOID, w.DWORD, ctypes.POINTER(w.DWORD), w.LPVOID)
prototype(psapi.EnumProcessModulesEx, w.BOOL, w.HANDLE, ctypes.POINTER(w.HMODULE), w.DWORD,
          ctypes.POINTER(w.DWORD), w.DWORD)
prototype(psapi.GetModuleFileNameExW, w.DWORD, w.HANDLE, w.HMODULE, w.LPWSTR, w.DWORD)


# ---------------------------------------------------------------- Server

def aux_pipe():
    session = w.DWORD()
    kernel32.ProcessIdToSessionId(kernel32.GetCurrentProcessId(), ctypes.byref(session))
    return f'{AUX_PIPE}-{session.value}'


def state():
    """当前候选。字段见 engine/contracts/README.md 的 Reading the current candidates。"""
    request = 'CandidateState'.encode('utf-16-le')
    reply, size = ctypes.create_string_buffer(REPLY_BYTES), w.DWORD()
    for attempt in range(5):  # Aux 管道只有一个实例，断开和重新等待之间会短暂连不上
        if kernel32.CallNamedPipeW(aux_pipe(), request, len(request), reply, REPLY_BYTES, ctypes.byref(size), 2000):
            return json.loads(reply.raw[:size.value])
        error = ctypes.get_last_error()
        time.sleep(0.02)
    if error == 2:
        raise Blocked('水杉的 Server 没有运行')
    raise Blocked(f'Server 没有回答候选查询（错误 {error}）；装的版本可能还没有 CandidateState')


def notify(message):
    """像设置窗口那样通知 Server，例如 ConfigChanged。"""
    data, written = message.encode('utf-16-le'), w.DWORD()
    for attempt in range(50):
        handle = kernel32.CreateFileW(aux_pipe(), 0xC0000000, 0, None, 3, 0, None)
        if handle != w.HANDLE(-1).value:
            ok = kernel32.WriteFile(handle, data, len(data), ctypes.byref(written), None)
            time.sleep(0.05)  # 立即关闭会让对方读不到
            kernel32.CloseHandle(handle)
            if ok:
                return
        time.sleep(0.02)
    raise Blocked(f'通知没有送达：{message}')


def settled(accept=lambda state: True, timeout=2.5, quiet=0.2):
    """等候选稳定：画到屏上的就是这一页，且 quiet 秒内没再变。返回 (状态, 是否满足 accept)。"""
    end = time.monotonic() + timeout
    time.sleep(0.1)
    last, since = None, 0.0
    while True:
        now = state()
        if now != last:
            last, since = now, time.monotonic()
        painted = not now['visible'] or now['painted_generation'] >= now['generation']
        if painted and time.monotonic() - since >= quiet and accept(now):
            return now, True
        if time.monotonic() > end:
            return now, False
        time.sleep(0.02)


# ---------------------------------------------------------------- 窗口与进程

def text_of(function, hwnd):
    buffer = ctypes.create_unicode_buffer(512)
    function(hwnd, buffer, 512)
    return buffer.value


def pid_of(hwnd):
    pid = w.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return pid.value


def exe_of(pid):
    process = kernel32.OpenProcess(0x1000, False, pid)
    if not process:
        return ''
    buffer, size = ctypes.create_unicode_buffer(1024), w.DWORD(1024)
    ok = kernel32.QueryFullProcessImageNameW(process, 0, buffer, ctypes.byref(size))
    kernel32.CloseHandle(process)
    return buffer.value if ok else ''


def windows():
    found = []

    def visit(hwnd, _):
        if user32.IsWindowVisible(hwnd) and text_of(user32.GetWindowTextW, hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(ENUM_WINDOWS(visit), 0)
    return found


def rect_of(hwnd):
    rect = w.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    return rect.left, rect.top, rect.right, rect.bottom


def candidate_rect():
    """候选窗的屏幕坐标。窗口隐藏时仍存在，是否显示看 state()['visible']。"""
    hwnd = user32.FindWindowW(*CANDIDATE_WINDOW)
    return rect_of(hwnd) if hwnd else None


def foreground():
    hwnd = user32.GetForegroundWindow()
    return user32.GetAncestor(hwnd, 3) if hwnd else None  # GA_ROOTOWNER


def refuse_forbidden(hwnd):
    name = pathlib.PureWindowsPath(exe_of(pid_of(hwnd))).name.lower()
    if name in FORBIDDEN:
        raise SystemExit(f'禁止对 {name} 自动操作：可能触发封号，只能由用户手动测')


def activate(hwnd):
    refuse_forbidden(hwnd)
    if foreground() == hwnd:
        return
    send([mouse_nudge()])  # 系统只让最近产生过输入的进程切换前台；位移为 0，光标不动
    user32.SetForegroundWindow(hwnd)
    end = time.monotonic() + 2
    while foreground() != hwnd:
        if time.monotonic() > end:
            raise Blocked('窗口没有切到前台')
        time.sleep(0.02)
    time.sleep(0.2)


def edit_of(hwnd):
    """窗口里的传统编辑框，没有时返回窗口自己。"""
    found = []

    def visit(child, _):
        if 'edit' in text_of(user32.GetClassNameW, child).lower():
            found.append(child)
        return True

    user32.EnumChildWindows(hwnd, ENUM_WINDOWS(visit), 0)
    return found[0] if found else hwnd


def window_text(hwnd):
    buffer, result = ctypes.create_unicode_buffer(65536), ctypes.c_size_t()
    if not user32.SendMessageTimeoutW(edit_of(hwnd), 0x000D, 65536, buffer, 2, 2000, ctypes.byref(result)):
        raise Blocked('读不到控件文字')
    return buffer.value


def clear_text(hwnd):
    """清空传统编辑框，只在两个用例之间用；要测的文字一律靠按键打进去。"""
    result = ctypes.c_size_t()
    user32.SendMessageTimeoutW(edit_of(hwnd), 0x000C, 0, ctypes.create_unicode_buffer(''), 2, 2000, ctypes.byref(result))


def loaded_dll(hwnd):
    process = kernel32.OpenProcess(0x0410, False, pid_of(hwnd))
    if not process:
        return None
    try:
        modules, needed = (w.HMODULE * 2048)(), w.DWORD()
        if not psapi.EnumProcessModulesEx(process, modules, ctypes.sizeof(modules), ctypes.byref(needed), 3):
            return None
        for module in modules[:min(needed.value // ctypes.sizeof(w.HMODULE), 2048)]:
            path = ctypes.create_unicode_buffer(1024)
            psapi.GetModuleFileNameExW(process, module, path, 1024)
            if path.value.lower().endswith('\\metasequoiaimetsf.dll'):
                return path.value
        return None
    finally:
        kernel32.CloseHandle(process)


def installed():
    """安装信息：VersionDir、ServerPath、DataDir。没装时为空。"""
    values = {}
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Metasequoia\MetasequoiaIME') as key:
            for name in ('VersionDir', 'ServerPath', 'DataDir'):
                try:
                    values[name] = winreg.QueryValueEx(key, name)[0]
                except FileNotFoundError:
                    pass
    except FileNotFoundError:
        pass
    return values


# ---------------------------------------------------------------- 按键

class KeyInput(ctypes.Structure):
    _fields_ = [('vk', w.WORD), ('scan', w.WORD), ('flags', w.DWORD), ('time', w.DWORD), ('extra', ctypes.c_size_t)]


class MouseInput(ctypes.Structure):
    _fields_ = [('dx', w.LONG), ('dy', w.LONG), ('data', w.DWORD), ('flags', w.DWORD), ('time', w.DWORD),
                ('extra', ctypes.c_size_t)]


class InputUnion(ctypes.Union):
    _fields_ = [('key', KeyInput), ('mouse', MouseInput)]


class Input(ctypes.Structure):
    _fields_ = [('type', w.DWORD), ('data', InputUnion)]


prototype(user32.SendInput, w.UINT, w.UINT, ctypes.POINTER(Input), ctypes.c_int)

MODIFIERS = {'shift': 0xA0, 'rshift': 0xA1, 'ctrl': 0xA2, 'rctrl': 0xA3, 'alt': 0xA4, 'ralt': 0xA5}
NAMED = {'space': 0x20, 'enter': 0x0D, 'tab': 0x09, 'esc': 0x1B, 'backspace': 0x08, 'delete': 0x2E, 'left': 0x25,
         'up': 0x26, 'right': 0x27, 'down': 0x28, 'pageup': 0x21, 'pagedown': 0x22, 'home': 0x24, 'end': 0x23,
         'capslock': 0x14, **{f'f{i}': 0x6F + i for i in range(1, 13)}, **{f'num{i}': 0x60 + i for i in range(10)}}
EXTENDED = {0xA3, 0xA5, 0x2E, 0x25, 0x26, 0x27, 0x28, 0x21, 0x22, 0x24, 0x23}
SYMBOLS = {';': 0xBA, '=': 0xBB, ',': 0xBC, '-': 0xBD, '.': 0xBE, '/': 0xBF, '`': 0xC0, '[': 0xDB, '\\': 0xDC,
           ']': 0xDD, "'": 0xDE, ' ': 0x20}
SHIFTED = dict(zip('!@#$%^&*()_+{}|:"<>?~', "1234567890-=[]\\;',./`"))


def key_of(char):
    """美式键盘：返回 (虚拟键码, 是否按 Shift)。"""
    if char in SHIFTED:
        return key_of(SHIFTED[char])[0], True
    if char in SYMBOLS:
        return SYMBOLS[char], False
    if char.isascii() and char.isalnum():
        return ord(char.upper()), char.isupper()
    raise ValueError(f'按键串里有不认识的键：{char!r}')


def parse(text):
    """按键串 → [(修饰键列表, 虚拟键码或 None)]。"""
    strokes, i = [], 0
    while i < len(text):
        close = text.find('>', i) if text[i] == '<' else -1
        if close < 0:
            key, shift = key_of(text[i])
            strokes.append(([MODIFIERS['shift']] if shift else [], key))
            i += 1
            continue
        modifiers, key = [], None
        for part in text[i + 1:close].split('+'):
            if part in MODIFIERS:
                modifiers.append(MODIFIERS[part])
            elif part in NAMED:
                key = NAMED[part]
            else:
                key, shift = key_of({'lt': '<', 'gt': '>'}.get(part, part))
                if shift and MODIFIERS['shift'] not in modifiers:
                    modifiers.append(MODIFIERS['shift'])
        strokes.append((modifiers, key))
        i = close + 1
    return strokes


def key_event(vk, down):
    scan = user32.MapVirtualKeyW(vk, 0)
    flags = (0 if down else 2) | (1 if vk in EXTENDED else 0)
    return Input(1, InputUnion(key=KeyInput(vk, scan, flags, 0, 0)))


def mouse_nudge():
    return Input(0, InputUnion(mouse=MouseInput(0, 0, 0, 1, 0, 0)))


def send(events):
    array = (Input * len(events))(*events)
    if user32.SendInput(len(events), array, ctypes.sizeof(Input)) != len(events):
        raise Blocked('系统没有接受按键：目标可能以管理员身份运行')


def press(hwnd, text, interval=0.02):
    """逐键发送。前台不是 hwnd 就停下，已按下的修饰键先抬起。"""
    refuse_forbidden(hwnd)
    for modifiers, key in parse(text):
        if foreground() != hwnd:
            raise FocusLost('目标窗口已不在前台，停止发键')
        held = []
        try:
            for modifier in modifiers:
                send([key_event(modifier, True)])
                held.append(modifier)
                time.sleep(0.005)
            if key is not None:
                send([key_event(key, True)])
                time.sleep(0.005)
                send([key_event(key, False)])
        finally:
            for modifier in reversed(held):
                time.sleep(0.005)
                send([key_event(modifier, False)])
        time.sleep(interval)


# ---------------------------------------------------------------- 当前输入法

class GUID(ctypes.Structure):
    _fields_ = [('a', w.DWORD), ('b', w.WORD), ('c', w.WORD), ('d', ctypes.c_ubyte * 8)]

    @classmethod
    def of(cls, text):
        value = cls()
        ole32.CLSIDFromString(ctypes.c_wchar_p(text), ctypes.byref(value))
        return value


class Profile(ctypes.Structure):
    _fields_ = [('type', w.DWORD), ('langid', w.WORD), ('clsid', GUID), ('profile', GUID), ('category', GUID),
                ('substitute', w.HKL), ('caps', w.DWORD), ('hkl', w.HKL), ('flags', w.DWORD)]


MSIME = ('{E3062E9A-D834-4637-8958-ED8CFA427D01}', '{4D59B1B4-D503-44AE-9259-BAD9BB2778AB}')


def profile_manager():
    try:
        ole32.CoInitializeEx(None, 2)
    except OSError:
        pass  # 已经初始化过
    manager = ctypes.c_void_p()
    ole32.CoCreateInstance(ctypes.byref(GUID.of('{33C53A50-F456-4884-B049-85FD643ECFED}')), None, 1,
                           ctypes.byref(GUID.of('{71C6E74C-0F28-11D8-A82A-00065B84435C}')), ctypes.byref(manager))
    table = ctypes.cast(ctypes.cast(manager, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    return manager, table


def active_profile():
    manager, table = profile_manager()
    call = ctypes.WINFUNCTYPE(ctypes.HRESULT, ctypes.c_void_p, ctypes.POINTER(GUID), ctypes.POINTER(Profile))(table[10])
    profile = Profile()
    call(manager, GUID.of('{34745C63-B2F0-4784-8B67-5E12C8701A31}'), ctypes.byref(profile))
    return profile


def activate_profile(profile):
    """切换整个会话的输入法，不只是本进程。"""
    manager, table = profile_manager()
    call = ctypes.WINFUNCTYPE(ctypes.HRESULT, ctypes.c_void_p, w.DWORD, w.WORD, ctypes.POINTER(GUID),
                              ctypes.POINTER(GUID), w.HKL, w.DWORD)(table[3])
    call(manager, profile.type, profile.langid, profile.clsid, profile.profile, profile.hkl, 0x20000004)


def msime_profile():
    return Profile(type=1, langid=0x0804, clsid=GUID.of(MSIME[0]), profile=GUID.of(MSIME[1]))


def is_msime(profile):
    return bytes(profile.clsid) == bytes(GUID.of(MSIME[0]))


# ---------------------------------------------------------------- 命令行

def main(args):
    sys.stdout.reconfigure(encoding='utf-8')
    show = lambda value: print(json.dumps(value, ensure_ascii=False, indent=1))
    command = args[0] if args else ''
    hwnd = int(args[1], 0) if len(args) > 1 and command != 'profile' else None
    if hwnd is not None and not user32.IsWindow(hwnd):
        raise SystemExit('窗口不存在')
    if command == 'state':
        show({**state(), 'candidate_rect': candidate_rect()})
    elif command == 'windows':
        for window in windows():
            print(window, pathlib.PureWindowsPath(exe_of(pid_of(window))).name, text_of(user32.GetWindowTextW, window),
                  sep='\t')
    elif command == 'keys' and len(args) == 3:
        press(hwnd, args[2])
        show(settled()[0])
    elif command == 'text' and hwnd:
        print(window_text(hwnd))
    elif command == 'activate' and hwnd:
        activate(hwnd)
    elif command == 'dll' and hwnd:
        print(loaded_dll(hwnd) or '没有加载水杉')
    elif command == 'profile':
        if args[1:] == ['msime']:
            activate_profile(msime_profile())
        print('水杉' if is_msime(active_profile()) else '其他输入法')
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv[1:]))
    except Blocked as problem:
        sys.exit(str(problem))
