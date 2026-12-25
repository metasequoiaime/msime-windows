"""Find one production function body for the windows and server fixtures that still compile extracted source."""

import re


TOKENS = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]',
    re.DOTALL,
)


def extract_body(source, marker):
    start = source.index(marker) + len(marker)
    opening = None
    depth = 0
    for token in TOKENS.finditer(source, start):
        if token.group() == '{':
            if opening is None:
                opening = token.start()
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if opening is not None and depth == 0:
                return source[opening:token.end()]
    raise ValueError(f'Unclosed production handler: {marker}')
