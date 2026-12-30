"""真实应用测试的用例，由 scripts/test-apps.py 执行。编号与 docs/development/release-testing.md 一致。

steps 里的字符串是要发的键（写法见 ime.py），其余是对当前候选的检查：发完前面的键，等候选稳定，再核对 Server
报告的候选、高亮、页码和输入串。检查不过就算失败，不管最后上屏的字对不对。
expect 是上屏后的完整文字，re.compile(...)（整串匹配），或 picked(n)：检查时看到的第 n 个候选。
core=True 的用例在每个应用里都跑，其余只在第一个应用里跑（--full 时全部应用都跑）。
词库和配置都在临时数据目录里，用例可以改词频、删候选。
"""
import re
from collections import namedtuple

Case = namedtuple('Case', 'id title steps expect config core skip')
Check = namedtuple('Check', 'about test')  # test(当前状态, 之前各次检查看到的状态)
Picked = namedtuple('Picked', 'index look prefix suffix')
CASES = []

TERMINALS = ('terminal', 'conhost')
HAN = '[\u4e00-\u9fff]'


def words(state):
    return [candidate['text'] for candidate in state['candidates']]


def first(*texts):
    return Check(f'首选是 {" / ".join(texts)}', lambda now, seen: words(now)[:1] and words(now)[0] in texts)


def has(text):
    return Check(f'这一页有 {text}', lambda now, seen: text in words(now))


def second(text):
    return Check(f'第二位是 {text}', lambda now, seen: words(now)[1:2] == [text])


def raw(text):
    return Check(f'输入串是 {text}', lambda now, seen: now['raw'] == text)


def highlight(index):
    return Check(f'高亮第 {index + 1} 个', lambda now, seen: now['selected'] == index and len(now['candidates']) > index)


def page(index):
    return Check(f'第 {index + 1} 页，内容与其他页不同', lambda now, seen: now['page'] == index and words(now) and all(
        (words(old) == words(now)) == (old['page'] == index) for old in seen))


def matches_candidate(pattern):
    return Check(f'这一页有符合 {pattern} 的候选',
                 lambda now, seen: any(re.fullmatch(pattern, word) for word in words(now)))


def ime_open(value):
    return Check('处于中文或日文' if value else '处于英文', lambda now, seen: (now['mode'] or {}).get('ime_open') is value)


def gone(index):
    return Check(f'刚才的第 {index + 1} 个候选不见了',
                 lambda now, seen: words(now) and words(seen[-1])[index] not in words(now))


NOTHING = Check('没有候选，候选窗已隐藏', lambda now, seen: not now['visible'] and not now['candidates'])
MANY = Check('候选铺满一页且还有下一页', lambda now, seen: len(now['candidates']) >= 3 and now['has_next_page'])


def picked(index, look=-1, prefix='', suffix=''):
    """上屏的应当正好是第 look 次检查时看到的第 index + 1 个候选。"""
    return Picked(index, look, prefix, suffix)


def expected_text(expect, seen):
    if isinstance(expect, Picked):
        return expect.prefix + words(seen[expect.look])[expect.index] + expect.suffix
    return expect


def matches(expect, text, seen):
    if hasattr(expect, 'fullmatch'):
        return bool(expect.fullmatch(text))
    return text == expected_text(expect, seen)


def add(id, title, steps, expect, config=None, core=False, skip=()):
    CASES.append(Case(id, title, steps, expect, config or {}, core, tuple(skip)))


SHUANGPIN = {'input.schema': 'shuangpin'}
JAPANESE = {'input.mode': 'japanese'}
NIHAO = ['nihao', first('你好'), '<space>']
ZHONGGUO = ['zhongguo', first('中国'), '<space>']

# ---- 全拼
add('QP-01', '词组，空格上屏', ['nihao', raw('nihao'), first('你好'), highlight(0), '<space>', NOTHING], '你好', core=True)
add('QP-02', '整句', ['jintiantianqizhenhao', first('今天天气真好'), '<space>'], '今天天气真好', core=True)
add('QP-03', '回车上屏原始字母', ['nihao', first('你好'), '<enter>', NOTHING], 'nihao', core=True)
add('QP-04', 'Esc 取消，不留字', ['nihao', first('你好'), '<esc>', NOTHING], '', core=True)
add('QP-05', '数字选第二个候选', ['shi', MANY, '2', NOTHING], picked(1, 0), core=True)
add('QP-06', '退格后继续输入', ['nihaoo', raw('nihaoo'), '<backspace>', raw('nihao'), first('你好'), '<space>'], '你好',
    core=True)
add('QP-07', '隔音符', ["xi'an", has('西安'), first('西安'), '<space>'], '西安')
add('QP-08', '简拼', ['zhly', first('致力于', '张靓颖'), '<space>'], picked(0))
add('QP-09', '减号等号翻页后选词', ['shi', page(0), '=', page(1), '-', page(0), '=', page(1), '1'], picked(0), core=True)
add('QP-10', '方向键移动高亮', ['shi', highlight(0), '<down>', highlight(1), '<space>'], picked(1))
add('QP-11', '四字短句整串上屏', ['nihaozhongguo', first('你好中国'), '<space>'], '你好中国')
add('QP-12', '长词前缀补全', ['zhonghuarenmin', second('中华人民共和国'), '2'], '中华人民共和国')
add('QP-13', '大写开头原样输入', ['NiDa', first('NiDa'), '<space>'], 'NiDa')
add('QP-14', '连续快速输入', ['nihao<space>zhongguo<space>nihao<space>', NOTHING], '你好中国你好', core=True)
add('QP-15', '纠错：相邻字母颠倒', ['sahng', first('上'), '<space>'], '上', {'quanpin.autocorrect_transposition': True})
add('QP-16', '模糊音 z/zh', ['zongwen', first('中文'), '<space>'], '中文',
    {'input.fuzzy_pinyin': True, 'input.fuzzy_seeded': True, 'input.fuzzy_z_zh': True})
add('QP-17', '以词定字：首字', ['zhongguo', first('中国'), '['], '中')
add('QP-18', '以词定字：末字', ['zhongguo', first('中国'), ']'], '国')
add('QP-19', '字母词', ['kalaok', has('卡拉OK'), '<esc>', NOTHING], '')
add('QP-20', '翻页键：逗号句号', ['shi', page(0), '.', page(1), ',', page(0), '<esc>'], '')
add('QP-21', '翻页键：Tab、PageUp、PageDown',
    ['shi', page(0), '<tab>', page(1), '<shift+tab>', page(0), '<pagedown>', page(1), '<pageup>', page(0), '<esc>'], '')

# ---- 双拼：九个方案各打「你好」和「星期」，后者区分 ing 的键位
for number, (schema, name, hello, week) in enumerate((
        ('xiaohe', '小鹤', 'nihc', 'xkqi'), ('ziranma', '自然码', 'nihk', 'xyqi'),
        ('shoudao', '首道', 'nihd', 'xgqi'), ('microsoft', '微软', 'nihk', 'x;qi'),
        ('sogou', '搜狗', 'nihk', 'x;qi'), ('ziguang', '紫光', 'nihq', 'x;qi'),
        ('zhinengabc', '智能ABC', 'nihk', 'xyqi'), ('guobiao', '国标', 'nihc', 'xjqi'),
        ('pinyinjiajia', '拼音加加', 'nihd', 'xqqi')), 1):
    add(f'SP-{number:02}', name, [hello, first('你好'), '<space>', week, has('星期'), '<space>'],
        picked(0, prefix='你好'), {**SHUANGPIN, 'input.shuangpin_schema': schema}, core=schema == 'xiaohe')
add('SP-10', 'Shift+回车上屏全拼', ['nihc', first('你好'), '<shift+enter>'], 'nihao', SHUANGPIN)
add('SP-11', '超级简拼 J 模式', ['Jnu', first('你说', '您是', '你是'), '<space>'], picked(0), SHUANGPIN)

# ---- 五笔
WUBI86 = {'input.schema': 'wubi', 'input.wubi_schema': 'wubi86'}
add('WB-01', '86：词组', ['khlg', has('中国'), first('中国'), '<space>'], '中国', WUBI86, core=True)
add('WB-02', '86：四码唯一自动上屏', ['jegd', NOTHING], '明天', WUBI86)
add('WB-03', '86：第五码顶字上屏', ['wqvb', first('你好'), 'k', raw('k'), 'hlg', first('中国'), '<space>'], '你好中国', WUBI86)
add('WB-04', '98：单字', ['kg', first('号'), '<space>'], '号', {**WUBI86, 'input.wubi_schema': 'wubi98'})
add('WB-05', '新世纪：单字', ['ent', first('力'), '<space>'], '力', {**WUBI86, 'input.wubi_schema': 'wubixsj'})
add('WB-06', 'z 键通配', ['zhlg', has('中国'), '<space>'], picked(0), {**WUBI86, 'input.wubi_z_mode': 'wildcard'})
add('WB-07', '五笔拼音混输', ['nihao', first('你好'), '<space>'], '你好', {**WUBI86, 'input.wubi_mixed_pinyin': True})
add('WB-08', '关闭四码自动上屏', ['jegd', first('明天'), '<space>'], '明天',
    {**WUBI86, 'input.wubi_four_code_auto_commit': False})

# ---- 注音、日语
add('ZY-01', '注音大千键位', ['su3cl3', '<enter>'], '你好', {'input.schema': 'zhuyin'})
add('JP-01', '罗马字转汉字', ['nihongo', first('日本語'), '<space>'], '日本語', JAPANESE, core=True)
add('JP-02', '回车上屏假名', ['sakura', has('桜'), '<enter>', NOTHING], 'さくら', JAPANESE)
add('JP-03', 'F7 转片假名', ['sakura', has('桜'), '<f7><enter>', NOTHING], 'サクラ', JAPANESE)
add('JP-04', '日语标点', [',.'], '、。', JAPANESE)
add('JP-05', 'JIS 假名直输', ['aq', MANY, '<enter>'], 'ちた', {**JAPANESE, 'input.japanese_schema': 'jis_kana'})
add('JP-06', '中文下 R 临时日语，之后回到中文', ['Rnihongo', first('日本語'), '<space>', *NIHAO], '日本語你好')
add('JP-07', '日语下 R 临时中文，之后回到日语',
    ['Rnihao', first('你好'), '<space>', 'nihongo', first('日本語'), '<space>'], '你好日本語', JAPANESE)

# ---- 辅助码
QUANPIN_HELP = {'helpcode.quanpin_helpcode': True}
SHUANGPIN_HELP = {**SHUANGPIN, 'helpcode.shuangpin_helpcode': True}
add('HC-01', '全拼双码（自然码）', ['niRE', first('你'), '<space>'], '你', QUANPIN_HELP)
add('HC-02', '翻页触发辅助码', ['ni', page(0), '=', page(1), 're', first('你'), '<space>'], '你',
    {**QUANPIN_HELP, 'helpcode.paging_helpcode_minus_equal': True})
add('HC-03', '双拼末尾直接辅助码（自然码）', ['nirE', first('你'), '<space>'], '你', SHUANGPIN_HELP)
add('HC-04', '双拼分号引导辅助码', ['ni;re', first('你'), '<space>'], '你',
    {**SHUANGPIN_HELP, 'helpcode.shuangpin_helpcode_direct': False})
add('HC-05', '双拼句中辅助码', ['ni`rhc', first('你好'), '<space>'], '你好',
    {**SHUANGPIN_HELP, 'helpcode.shuangpin_helpcode_direct': False, 'helpcode.shuangpin_mid_sentence_helpcode': True})
add('HC-06', '双拼直接辅助码（万象式）', ['nire/hc', first('你好'), '<space>'], '你好',
    {**SHUANGPIN_HELP, 'helpcode.shuangpin_direct_helpcode': True})

# ---- 中英文与英文候选
add('EN-01', 'Shift 切英文再切回', ['<shift>', ime_open(False), 'abc', NOTHING, '<shift>', ime_open(True), *NIHAO], 'abc你好',
    core=True)
add('EN-02', '输入中按 Shift，字母上屏并切英文', ['ni', raw('ni'), '<shift>', NOTHING, ime_open(False), 'hao<shift>'], 'nihao',
    core=True)
add('EN-03', '英文候选模式，选词补空格',
    ['<ctrl+shift+e>', 'hello', first('hello'), '<space>', NOTHING, '<ctrl+shift+e>'], 'hello ', core=True)
add('EN-04', '英文候选跟随大小写', ['<ctrl+shift+e>', 'Hello', first('Hello'), '<space><ctrl+shift+e>'], 'Hello ')
add('EN-05', '中英文间自动加空格', [*NIHAO, '<shift>', ime_open(False), 'abc<shift>', ime_open(True), *ZHONGGUO],
    '你好abc 中国', {'input.chinese_ascii_spacing': True}, skip=TERMINALS)
add('EN-06', 'Y 临时英文，之后回到中文', ['Yhello', first('hello'), '<space>', *NIHAO], re.compile('hello ?你好'))
add('EN-07', '中英混输', ['hello', has('hello'), '<esc>', NOTHING], '')
add('EN-08', '英文短语', ['<ctrl+shift+e>', 'inspiteof', has('in spite of'), '<esc><ctrl+shift+e>'], '')
add('EN-09', '英文拼写纠错', ['<ctrl+shift+e>', 'kerrage', has('courage'), '<esc><ctrl+shift+e>'], '')
add('EN-10', 'Ctrl+Alt+空格切换语言',
    ['<ctrl+alt+space>', ime_open(False), 'abc', '<ctrl+alt+space>', ime_open(True), *NIHAO], 'abc你好', core=True)

# ---- 标点与全半角
add('PU-01', '中文标点', [',.?!:'], '，。？！：', core=True)
add('PU-02', '顿号、省略号、破折号', ['\\^_'], '、……——', core=True)
add('PU-03', '成对标点补全，光标在中间', ['(', *NIHAO], '（你好）', core=True, skip=TERMINALS)
add('PU-04', '标点顶首选上屏', ['nihao', first('你好'), '!', NOTHING], '你好！', core=True)  # 逗号句号有候选时默认翻页
add('PU-05', 'Ctrl+. 切英文标点再切回', ['<ctrl+.>', ',', '<ctrl+.>', ','], ',，', skip=TERMINALS)
add('PU-06', 'Ctrl+Shift+空格切全角再切回', ['<ctrl+shift+space>', '1', '<ctrl+shift+space>', '1'], '１1')
SMART = {'input.smart_punctuation': True}
add('PU-07', '智能标点：标点后按空格转英文', [*NIHAO, ',', NOTHING, '<space>'], '你好,',
    {**SMART, 'input.smart_punctuation_space_convert': True}, core=True, skip=TERMINALS)
add('PU-08', '智能标点：数字后直出', ['3.14'], '3.14', {**SMART, 'input.smart_punctuation_direct_digit': True})
add('PU-09', '标点锁定为英文', [*NIHAO, ','], '你好,', {'input.punctuation_lock': 'english'})
add('PU-10', '成对标点嵌套，右括号跳过已补的一半', ['(<lt>', *NIHAO, '<gt>)', *ZHONGGUO], '（《你好》）中国', skip=TERMINALS)
add('PU-11', '左右引号', ['"', *NIHAO, '"'], '“你好”', core=True, skip=TERMINALS)
add('PU-12', '连续快打 Shift 符号，不误切中英文', ['?!?!?!?!', ime_open(True)], '？！？！？！？！', core=True)
add('PU-13', '按 Tab 跳出成对标点', ['(', *NIHAO, '<tab>', *ZHONGGUO], '（你好）中国', {'input.tab_jumps_out_of_pair': True},
    skip=TERMINALS)
add('PU-14', '小键盘输入数字', ['abc<num1><num2>', raw('abc12'), '<enter>'], 'abc12', {'input.numpad_types_digits': True})
add('PU-15', '小键盘数字选词', ['shi', MANY, '<num2>'], picked(1))

# ---- 候选
add('CD-01', '分号选第二候选', ['shi', MANY, ';'], picked(1), {'input.second_third_semicolon_quote': True})
add('CD-02', '左 Shift 选第二候选，不切英文', ['shi', MANY, '<shift>', NOTHING, ime_open(True)], picked(1, 0),
    {'input.second_third_shift': True})
add('CD-03', '繁体输出', ['zhongguo', first('中國'), '<space>'], '中國', {'input.character_set': 'traditional'})
add('CD-04', 'Ctrl+Shift+F 切繁体再切回',
    ['<ctrl+shift+f>', 'zhongguo', first('中國'), '<space>', '<ctrl+shift+f>', *ZHONGGUO], '中國中国')
add('CD-05', '调频：选过的候选下次排第一', ['shi', MANY, '3', 'shi', Check('刚选过的第三个候选排到首位', lambda now, seen: words(
    now)[:1] == words(seen[0])[2:3]), '<esc>'], picked(2, 0), {'frequency_adjustment.mode': 'pin'})
add('CD-06', '竖排候选窗选词', ['shi', MANY, '3'], picked(2), {'appearance.candidate_window_layout': 'vertical'})
add('CD-07', 'Ctrl+Shift+Alt+数字删候选', ['shi', MANY, '<ctrl+shift+alt+2>', gone(1), '<esc>'], '')
add('CD-08', '每页候选数', ['shi', Check('一页三个候选', lambda now, seen: len(now['candidates']) == 3), '<esc>'], '',
    {'appearance.page_size': 3})
add('CD-09', '分段选词后退格还原', ['wochuang', MANY, Check('首页有「我」', lambda now, seen: '我' in words(now)), '<esc>', NOTHING],
    '')

# ---- 快捷模式与混输
DATE = r'\d{4}\D\d{1,2}\D\d{1,2}\D?'
add('QM-01', 'T 日期', ['Trq', matches_candidate(DATE), '<space>'], picked(0))
add('QM-02', 'T 指定日期', ['T20241225', matches_candidate(r'2024\D12\D25\D?'), '<space>'], picked(0))
add('QM-03', 'U 部件拆字', ['Uririri', first('晶'), '<space>'], '晶')
add('QM-04', 'V 算式', ['V1+2*3', has('7'), '<enter>'], '7')
add('QM-05', 'V 数字转中文，字母选词', ['V123', has('一百二十三'), 'b'], picked(1))
add('QM-06', 'S 符号', ['Salpha', first('α'), '<space>'], 'α')
add('QM-07', 'E 表情', ['Exiaolian', first('😀'), '<space>'], '😀', {'utility.emoji_mode': True})
add('QM-08', 'M 颜文字', ['Mkiss', MANY, '<space>'], picked(0), {'utility.kaomoji_mode': True})
add('QM-09', '日期混入候选', ['rq', matches_candidate(DATE), '<esc>'], '')
add('QM-10', '符号混入候选', ['alpha', has('α'), '<esc>'], '')
add('QM-11', '表情混入候选', ['xiaolian', has('😀'), '<esc>'], '', {'general.emoji_mixed_input': True})
add('QM-12', '混输总开关关闭', ['alpha', Check('没有 α', lambda now, seen: words(now) and 'α' not in words(now)), '<esc>'], '',
    {'utility.mixed_candidates': False})
add('QM-13', '双拼下的 U 模式', ['Ukzkzkz', first('品'), '<space>'], '品', SHUANGPIN)
add('QM-20', '全拼小写 u 进 U 模式', ['uririri', first('晶'), '<space>'], '晶')
add('QM-21', 'U 模式下打英文，回车原样上屏', ['update', '<enter>'], 'update')
add('QM-22', '关闭 U 模式后打 u 开头的字母词', ['upan', has('U盘'), '<esc>'], '', {'utility.radical_mode': False})

# 这些不是「发键、比文字」，在 scripts/test-apps.py 里单独实现。
WINDOW_CASE = ('WN-01', '候选窗贴着应用窗口，取消后消失')
FOCUS_CASES = {'FO-01': '两个应用间切换，未选的拼音不串到另一个应用', 'FO-02': '中英文状态按应用记忆'}
