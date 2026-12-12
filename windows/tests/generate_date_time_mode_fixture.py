"""Compile the production Shift+T sync code in isolation: the TSF key classifier and the DateTimeModeChanged handler.

Neither the key classifier (a CCompositionProcessorEngine member) nor the worker branch can be instantiated
without the TSF service, so both are extracted from the production sources. The switch declaration and the
message alias are taken from Ipc.h the same way. Every marker must exist exactly once in its file: a removed or
renamed branch makes the generator fail, which fails the build.
"""

from pathlib import Path
import sys

from generate_reconnect_fixture import extract_body


KEY_CLASSIFIER = 'bool CCompositionProcessorEngine::IsDateTimeInputKey('
WORKER_BRANCH = 'else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::DateTimeModeChanged)'
SWITCH_DECLARATION = 'inline std::atomic_bool DateTimeModeEnabled{false};'
MESSAGE_ALIAS = 'namespace DataToTsfWorkerThreadMsgType = FanyImeWorkerReplyType;'


def line_containing(source, text):
    index = source.index(text)
    start = source.rfind('\n', 0, index) + 1
    end = source.index('\n', index)
    return source[start:end]


def parameter_list(source, marker):
    opening = source.index(marker) + len(marker) - 1
    return source[opening:source.index(')', opening) + 1]


def generate(key_path, worker_path, ipc_path, output_path):
    key = Path(key_path).read_text(encoding='utf-8')
    worker = Path(worker_path).read_text(encoding='utf-8')
    ipc = Path(ipc_path).read_text(encoding='utf-8')
    generated = '// Generated from the production Shift+T sync code; do not edit.\n'
    generated += 'namespace Global\n{\n'
    generated += line_containing(ipc, SWITCH_DECLARATION) + '\n'
    generated += line_containing(ipc, MESSAGE_ALIAS) + '\n'
    generated += '}\n'
    generated += 'bool IsDateTimeInputKey' + parameter_list(key, KEY_CLASSIFIER) + ' '
    generated += extract_body(key, KEY_CLASSIFIER) + '\n'
    generated += 'void HandleDateTimeModeChanged(const Buf &buf)\n{\n    '
    generated += WORKER_BRANCH.replace('else if', 'if', 1) + ' ' + extract_body(worker, WORKER_BRANCH) + '\n}\n'
    Path(output_path).write_text(generated, encoding='utf-8')


if __name__ == '__main__':
    generate(*sys.argv[1:])
