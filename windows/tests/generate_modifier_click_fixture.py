from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
from fixture_source import extract_body


HOTKEY_FUNCTIONS = (
    'void CMetasequoiaIME::_TrackModifierHotkeyArming(WPARAM wParam, LPARAM lParam, bool isKeyUp)',
    'void CMetasequoiaIME::_DisarmModifierHotkeyAfterMouseClick(WPARAM wParam)',
    'bool CMetasequoiaIME::_MatchModifierReleaseHotkey(WPARAM wParam, _Out_ GUID *hotkeyGuid)',
    'LRESULT CALLBACK CMetasequoiaIME::_BareShiftKeyboardHookProc(int code, WPARAM wParam, LPARAM lParam)',
)
PARAMETERS = '(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten)'


def generate(hotkeys_path, sink_path, output_path):
    hotkeys = Path(hotkeys_path).read_text(encoding='utf-8')
    sink = Path(sink_path).read_text(encoding='utf-8')
    generated = 'namespace\n' + extract_body(hotkeys, '\nnamespace\n') + '\n'
    for signature in HOTKEY_FUNCTIONS:
        generated += signature + ' ' + extract_body(hotkeys, signature) + '\n'
    for name in ('OnTestKeyUp', 'OnKeyUp'):
        body = extract_body(sink, f'STDAPI CMetasequoiaIME::{name}{PARAMETERS}')
        generated += f'HRESULT CMetasequoiaIME::{name}{PARAMETERS} {body}\n'
    Path(output_path).write_text(generated, encoding='utf-8')


if __name__ == '__main__':
    generate(*sys.argv[1:])
