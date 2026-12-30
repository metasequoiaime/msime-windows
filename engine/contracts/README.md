# Product contracts

These headers are independently consumable C++17 contracts. Including them does not link the input engine, start threads, access dictionaries, or require any third-party code. The TSF text service consumes only these headers; the server consumes the same source by linking the engine. Both live in this repository — `windows/` and `server/` — and so does the engine, so one commit covers all three and there is no pin to keep in step.

`windows_ipc.h` owns the wire layouts, pipe names, opcodes and the two commit-reply wait bounds that both the TSF DLL and the server budget against. `voice_composition_pipe.h` owns voice framing. `uiless_page.h` owns the candidate-page payload for UI-less (host-drawn) clients. `creating_word_payload.h` owns the tab-separated text of the `NeedToCreateWord` and `CompositionRestored` replies. Consumers may wrap these headers but must not duplicate their definitions.

`punctuation/policy.json` is the source of truth for the ASCII punctuation keys and their Chinese
translations. Its generated `policy.h` is consumed by the engine and included directly by the hosts
that route punctuation keys. Stateful quote alternation and nested book-title marks remain
part of the same contract, rather than being re-created in each host.

`product_lock.py` contains the shared product-lock primitives used by the three platform locks.
See [`product_lock.md`](product_lock.md) for the vendoring and byte-equality rule.

## Main handshake

Reverse endpoints retain their 16-byte hello and PipeReady acknowledgement. Once both endpoints are registered, the new client sends the existing 304-byte ClientHello with:

| Field | Meaning |
|---|---|
| keycode | MSIP magic |
| wch | Major wire protocol version |
| point[0] | Minor additive version |
| modifiers_down | Supported capability bits |
| point[1] | Required capability bits |
| request_id | Nonzero registration correlation ID |

The Server sends ProtocolReady or ProtocolMismatch on the registered reply endpoint before activating the main route. The reply echoes the correlation ID and contains major/minor, negotiated capabilities and magic in the first six UTF-16 units. These packets are consumed only during registration and are never text commits.

Existing DLLs with unversioned hello remain accepted by the new Server using the established v1 semantics; they receive no new opcode. New DLLs require an acknowledgement from the new Server within the existing bounded handshake budget. Against an old or incompatible Server they remain disconnected and use the existing raw-input fallback, rather than interpreting unnegotiated frames. A late acknowledgement from an old registration cannot authorize another one.

Append opcodes; never change released values or reuse them. An incompatible layout needs a new major protocol and an explicit migration, not another copy of a header. Minor additions must be optional capabilities.

`CharacterSetShortcut` is optional and is not included in the default capability set.
Windows implementations that support it pass `Capabilities | CharacterSetShortcut`
to `Hello` / `Negotiate`. Only after negotiating this bit may a Chinese-mode client
consume Ctrl+Shift+F (no Alt or Windows modifier) and send the existing `KeyEvent`
with keycode `F` and Shift/Control modifier bits. The server toggles the persisted
character set without clearing composition, and refreshes the current candidate
page and toolbar. It sends no key reply. Clients suppress auto-repeat and must not
replay an ambiguously delivered toggle; older peers simply omit the optional bit.

`tests/windows_ipc_contract.cpp` executes wire-layout/upgrade/framing cases on all Engine CI platforms and both Windows TSF architectures.

`LanguageSwitchRequest` (bit 6) is optional. The three-language rotation feature itself was
removed. After matching a hotkey through the existing shortcut handler, a supporting client
sends a normalized `VK_SHIFT`
whose `modifiers_down` carries
`FanyImeMultilingualInput::EncodeLanguageSwitchRequest(ime_open, japanese)`: an explicit request bit plus
the client's own OPENCLOSE and native-language state. A plain `VK_SHIFT` is still the binary
toggle and is never treated as a request, and raw Shift key-down events never request one.
The Server computes the destination from the request's state with
`FanyImeMultilingualInput::DestinationForTarget`. The Server retains any already selected word
prefix and commits the remaining raw spelling, matching the existing language toggle. It
replies with `LanguageSwitchDestination`: destination (`0` Chinese, `1` Japanese, `2` English), a tab
separator, and the exact text to commit. The client commits and ends composition before
applying the destination compartment in the same edit session. The Server must not also send
a worker candidate commit or compartment switch for that key, and leaves the requester out of
the `InputModeChanged` broadcast: the reply is that client's language update.
Clients that did not negotiate the capability retain their existing language toggle.

`LanguageSwitchTarget` (bit 23) is optional. The Server reads the shared
`[keybindings] language_switch_target` setting (`follow` or `chinese_japanese`) and sends
the resolved destination to TSF in Worker `LanguageSwitchTargetChanged` (opcode 52, payload
one character `0`..`1` in `FanyImeMultilingualInput::Target` order). The DLL projects the next
keys with `DestinationForTarget` from that Server value instead of reading `config.toml`, so
AppContainer hosts get the same target. `follow` keeps the default-language/English toggle;
`chinese_japanese` uses the explicit request path above. Clients without the bit keep the
legacy behavior, and `LegacyLanguageCycleChanged` stays a legacy compatibility message with
the rotation disabled.

### Temporary Japanese long vowels

`TemporaryJapaneseLongVowel` (bit 8) is optional. Only clients that negotiate it
receive Worker `TemporaryJapanesePolicyChanged` (opcode 36). Its payload is one
UTF-16 character `0` through `3`: bit 0 allows Shift+R for the underlying Chinese
scheme (quanpin/shuangpin and `utility.r_mode` enabled); bit 1 indicates dedicated
English candidates. Full Japanese mode retains its existing behavior.

With bit 0 set and bit 1 clear, a composition beginning with uppercase `R` uses
the Japanese minus/equal key policy: ASCII `-` extends romaji with a long vowel;
`_`, `=` and `+` use the existing Japanese punctuation path. The visible R prefix
is excluded from engine input. Shared classification is in
`temporary_japanese_input.h`; both normal and deferred TSF classifiers use it.
Policy is sent on activation before FocusSessionReady, on Worker registration,
and when configuration or dedicated English mode changes. A TIP keeps policy
per bound service, clears it on disconnect, and ignores replaced-pipe frames.
Older clients and older Servers retain temporary R mode's previous key policy.

### Server-initiated composition cancel

`ServerCompositionCancel` (bit 9) is optional. Only clients that negotiate it
receive Worker `CancelComposition` (opcode 42, empty payload): drop the current
composition without committing, as Esc does. The Server sends it after clearing
its own composition for a shortcut its low-level keyboard hook caught while the
candidate window was shown (Ctrl+Alt+Enter, the DR Dict preedit lookup); some
hosts never hand Alt chords to TSF. The client applies it only to the focus
session and composition epoch current when it arrives. For a client without the
bit the Server performs the lookup and leaves both compositions as they were.

### Focus field attestation

`FocusFieldAttestation` (bit 10) is optional. A client that negotiated it sends
Main `FocusFieldState` (event 18) right after each successful `ClientActivated`
and whenever its focused TSF document or that document's top context changes.
`request_id` is the focus token of the activation the state belongs to,
`keycode` is `1` when the document has a context that is not read-only, and
`modifiers_down` is a per-thread serial that changes with the focused field.
The event never activates or re-routes a client; the Server only records it for
the client's current focus token and ignores a state whose token is stale.

The Server's voice input treats a positive state on the foreground-bound active
client as the input target's editability and identity (TSF serial plus the
focused HWND and the foreground window), instead of UI Automation alone. That
covers hosts whose UIA tree does not reach the text field (WebView2 visual
hosting without an automation provider, a focused HWND and UIA element in
different processes) and Chromium's lazily enabled accessibility, whose first
query emits focus events that do not move the input. Without a positive state,
or against an older client, the Server keeps the UIA-based decision.

### Long commit text

`LongCommitText` (bit 20) is optional. A reply that commits text (`Normal` or
`CommitExactText`) holds at most 199 UTF-16 units in one packet; quick phrases
may be up to 4096. Only to a client that negotiated the bit does the Server send
a longer text, as reply `CommitLongText` (opcode 16) frames defined in
`long_commit_text.h`: every frame carries the request id of the reply and a
header of flags (first/last), a non-zero generation and the base type the text
stands for. The Server writes all frames of one text back to back on the reply
pipe inside one critical section, and the cap keeps a whole text (at most 23
frames) below the reply pipe buffer, so there is no acknowledgement, window or
flow control. The client assembles them on its normal reply read path and hands
its consumer one reply of the base type; any frame that does not continue the
text in progress is a broken stream and takes the existing malformed-frame
reset. A client without the bit gets `OutofRange` for such a selection, and the
composition stays as it was.

### Verbatim candidate text

`VerbatimCandidate` (bit 21) is optional. The Server answers a committed quick
phrase with reply `NormalVerbatim` (opcode 17): its `candidate_string` is the
Normal candidate text, but the user wrote it and the client must commit it
without character-width conversion. The client still appends punctuation where
it would for `Normal`. Without the bit the Server keeps sending `Normal`, so an
older client never receives an unknown opcode. Long verbatim texts keep the
same reply type as their base type (`long_commit_text.h`).

### Japanese bracket candidates

`JapaneseBracketCandidates` (bit 22) is optional. With
`input.japanese_bracket_candidates` enabled, a supporting Server may answer a
standalone `[` `]` `{` `}` in full-width Japanese punctuation mode with a fresh
`CompositionRestored` payload whose remaining raw is that one bracket and whose
committed word is empty. The reply starts a one-key candidate composition; the
usual candidate selection path commits the chosen bracket. Only a client that
can start a Roman Japanese composition from an empty state (an old DLL would
swallow the reply) advertises the bit. Other clients keep the existing direct
`CommitExactText` behavior.

### Language switch caught by the Server

`ServerLanguageSwitchHotkey` (bit 25) is optional. Many hosts never hand Alt chords to TSF, so the Server's keyboard
hook recognises Ctrl+Alt+Space and sends Worker `SwitchLanguageByHotkey` (opcode 56, no payload) to the active client,
which runs the same path as its own hotkey. The Server takes the key only from a client that negotiated the bit; for
every other client it leaves the chord to the application.

### Reading the current candidates

A client that writes `CandidateState` (UTF-16, no terminator) to the Aux pipe gets one UTF-8 JSON message back, at most
`FANY_IME_AUX_REPLY_MAX_BYTES`, and closes the pipe once it has read it. Tests that drive real applications use it to
check the candidates without looking at pixels; `tests/app/ime.py` is the client. The Server answers only a process of
the same user that is at least medium integrity and not an app container, the gate `ConfigChanged` uses. The request
changes nothing in the Server.

| Field | Meaning |
|---|---|
| `version` | 1; fields may be added without raising it |
| `visible`, `phase` | whether the candidate window is on screen: `hidden`, `awaiting_anchor`, `shown`, `paint_failed` |
| `generation`, `painted_generation` | the page in `candidates`, and the last one drawn; equal once the screen shows this page |
| `client_pid` | process whose input field owns the candidates |
| `raw`, `segmented`, `picked`, `caret` | keys typed so far, their segmentation, the words already picked, the caret in `raw` |
| `candidates[]` | `text` is what gets committed; `shown`, `annotation`, `badge`, `translation`, `phonetic`, `fixed` are what is drawn |
| `selected`, `page`, `page_count`, `has_previous_page`, `has_next_page`, `letter_labels` | all indexes are 0-based |
| `english_candidates` | the separate English candidate mode is on |
| `mode` | `ime_open` (Chinese or Japanese), `full_width`, `native_punctuation`, `caps_lock`; null before the first report |

### Host settings snapshot

`HostSettingsSnapshot` (bit 24) is optional. Only clients that negotiate it receive Worker `HostSettingsSnapshot`
(opcode 55): the settings the TSF DLL otherwise reads from `config.toml`, as the Server holds them. `host_settings.h`
owns the fields, the encoding and the assembler. The Server sends the whole set after negotiating a Main connection,
on activation, and when a loaded configuration change alters it. A set spans several frames written back to back;
the assembler yields it only when every frame of one revision arrived in order, ignores an unknown format version and
skips unknown fields. A known field the set does not carry is marked absent, and the client answers that one field the
way it does without a snapshot. Revisions only grow while one Server process runs; the client starts over with each new
Worker connection, so a restarted Server is heard from revision 1.
A set too large for the frame limit is sent as an empty one, which withdraws the earlier snapshot so
the client reads the file again.

`vim_mode_apps.h` holds the one reader of `input.vim_mode_apps`, used by both sides.
