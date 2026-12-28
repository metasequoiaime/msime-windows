"""Compile the production composition hand-off against doubles; no TIP registration."""

from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
from fixture_source import extract_body


service, composition, output = map(Path, sys.argv[1:])
generated = "// Generated from the production composition hand-off; do not edit.\n"
for path, result, name in (
    (service, "bool", "_EndCompositionBeforeSessionRestart"),
    (service, "void", "_HoldResetSlot"),
    (service, "void", "_ReleaseStateOfPoppedContext"),
    (service, "void", "_DrainPoppedContexts"),
    (service, "HRESULT", "_RequestCompositionResetEditSession"),
    (composition, "void", "_HandleKeepTypedTextAndEndComposition"),
):
    source = path.read_text(encoding="utf-8")
    marker = result + " CMetasequoiaIME::" + name + "("
    start = source.index(marker)
    signature = source[start:source.index("{", start)].strip().replace("_In_ ", "")
    generated += signature + "\n" + extract_body(source, marker) + "\n"
output.write_text(generated, encoding="utf-8")
