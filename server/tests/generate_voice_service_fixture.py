"""Run production voice control/delivery bodies with capture, network and UI doubles."""

from pathlib import Path
import re
import sys

# Reuse the repository's C++ body extractor rather than copy its parser.
source_path, helper_dir, output_path = map(Path, sys.argv[1:])
sys.path.insert(0, str(helper_dir))
from fixture_source import extract_body

source = source_path.read_text(encoding="utf-8")
header = "// Generated from voice_input_service.cpp; do not edit.\n"
state = header
for name in ("InlineComposition", "ControlQueue", "VoiceSession"):
    signature = f"struct {name}"
    match = re.search(r"^" + signature + r"\n\{", source, re.MULTILINE)
    if match is None:
        raise ValueError(f"Production struct not found: {name}")
    state += signature + "\n" + extract_body(source[match.start():], signature) + ";\n"
output_path.with_name("voice_service_state.h").write_text(state, encoding="utf-8")
generated = header
for name in (
    "ApplyLockRequest", "EnqueueControlCommand", "ControlLoop", "NormalizeCommitMode", "OwnerRouteValid",
    "SendVoiceCompositionToOwner", "ResetInlinePreeditState", "CancelInlinePreeditFor",
    "CancelInlinePreeditOnControlThread", "SendTextViaTsf", "CommitRecognizedText",
    "InvalidateVoiceSession", "EnqueueCancelFromUi", "StopRecording",
    "CancelRecordingForSession", "CancelRecording", "DiscardRecording",
):
    match = re.search(r"^\w[\w:<> ]*\b" + name + r"\([^;{]*\)\n\{", source, re.MULTILINE)
    if match is None:
        raise ValueError(f"Production function not found: {name}")
    signature = match.group()[:-1].strip()
    generated += signature + "\n" + extract_body(source[match.start():], signature) + "\n"
output_path.write_text(generated, encoding="utf-8")
