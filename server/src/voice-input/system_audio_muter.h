#pragma once

namespace VoiceInput
{
// Mutes other processes' playback on the default output device, or with a
// non-zero keep_percent lowers each to that share of its own volume. Our own cue
// sounds keep playing. Restore is idempotent and also clears a leftover mute
// from a previous crash.
void MuteOtherSystemAudio(int keep_percent);
void RestoreOtherSystemAudio();
} // namespace VoiceInput
