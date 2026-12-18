# Kala → VL70-m MIDI output: project brief

This is the context for a new Kala feature: sending MIDI out of Kala to control external hardware synthesizers, starting with the Yamaha VL70-m. It was worked out in a planning conversation with Nimus, Kala's developer, before any code was written. Read it in full before touching anything.

## Read first, in this order

1. `CLAUDE.md` — orientation, build steps, current working style.
2. `Claude-sounit-builder.md` — the container/port/connection vocabulary this feature extends. Confirm the terms used below against this file; some of what's described here was worked out without access to it and may not match the real vocabulary exactly.
3. `Claude-companion.md` — Anima's tool architecture, for later reference once this container needs its own agent tools.
4. `VL-Wizard Manual (draft).md` An app specially designed to create, modify, organize the voice patches of the VL70m giving deeper acces to parameters.
5. `VL70mE2.md` — the VL70-m's own manual. Its MIDI Data Format section (CC list, NRPN addresses, RPN, SysEx format) is the protocol reference for phases 3 onward.

## What this feature is

A new container type in Kala's sound-engine graph: one MIDI-out port, several CC/NRPN-mapped input ports, sitting where an internal "SignalOut" container currently sits. It's an adapter, not a special case — the same Modifier containers (Envelope, Physics, etc.) and the same connection combinators (through, add, subtract, weight) that drive internal synthesis now drive external hardware instead. The VL70-m is the first target; the container's definition should stay data, not hardcoded, so other synths can follow later.

## Why it exists

Not "add MIDI support" as a checkbox. Nimus has played the VL70-m for over twenty years — first with a WX7, then a WX5, and separately experimented with an FCB1010 plus two expression pedals. Even good wind-controller sensors couldn't drive more than a couple of the VL70-m's expressive dimensions continuously and simultaneously, because a body only has so many independently-controllable channels at once. The FCB1010 route added access at the cost of the playing no longer feeling like wind playing, and still left territory out.

The VL70-m's physical model has far more independently addressable continuous parameters per element than any performer could drive live: growl, throat formant, harmonic enhancer, damping, absorption, tonguing, scream, breath noise, embouchure (upper and lower depth), on top of pitch and breath. Kala was never trying to be performed live — a composer shapes one curve at a time, with unlimited editing time, and Kala plays them all back together afterward, in sync, at zero motor-coordination cost. So the actual target for this feature is several of those element-level curves running independently on one sustained note — expressive territory this setup has never reached in twenty years, not a MIDI-parity feature.

## Decisions already made

Treat these as settled unless something concrete contradicts them during implementation — don't relitigate from scratch.

- **Timing model — bake, then dispatch.** Kala's engine is offline everywhere else: notes render to buffers in a background thread, the audio thread just mixes cached PCM. Real hardware can't be pre-rendered — it only exists in real time. Resolve this by keeping the same precompute philosophy: a background pass walks a note's curves, resamples them for the MIDI pipeline speed, applies the connection combinators, and bakes a timestamped list of MIDI messages — the MIDI equivalent of a `noteRender`. A separate, lightweight real-time thread walks that list and fires messages in sync with the transport during playback. Two levels of playback: 1.- live for a small section that is under construction (you don't want to have to re-record the whole thing just because you change one setting on one note), 2.- playback with simultaneous recording or "baking" in DAW parlance. This is then just added to the rest of the pre-rendered audio for playback/save/load with the rest.

- **This container is a solo voice, not a polyphonic target.** The VL70-m is confirmed monophonic — one note, full stop. Build the container that way rather than adding voice-stealing logic. Two overlapping notes routed to it is an authoring conflict Kala should flag, not something to silently resolve. Give the container a declared max-polyphony property now, even fixed at 1, so this doesn't need rework when a genuinely polyphonic synth is added later.
- **Controller bandwidth is two-tier, not uniform.** Plain CC, pitch bend, and aftertouch (breath CC2, volume CC7, expression CC11, foot CC4, modulation CC1, pitch bend) are 2–3 byte messages and cheap — twenty years of continuous breath and pitch-bend streaming from WX7/WX5 into this exact module confirms that tier handles sustained continuous traffic fine. NRPN-addressed parameters (filter, vibrato, EG times, and the element-level dimensions above) cost 4–6 bytes per update and are unproven at high rates, especially several at once — no wind controller ever drove more than two or three of these continuously and simultaneously. Test this deliberately (see roadmap) rather than assume it. Resampling/rate control for MIDI output should be a per-port budget, not one global slider — tight for the cheap tier, looser or delta-thresholded for the NRPN tier.
- **Dynamics maps to Volume (CC7), not Breath (CC2).** Reversed 2026-08-19 on Nimus's Reaper test against the module: a bare note plays a uniform sound; CC7, CC11 and CC2 lanes each affect the patch differently and can be sent simultaneously, and CC7 is the one compulsory controller. Cost of the reversal: CC7 dynamics is amplitude-only — the tone stays uniform at every level, dropping the breathier-tone-at-low-breath behavior Phase 2 verified from CC2. Gain: breath CC2 becomes a free, independent row (pressure/timbre curve), decoupling loudness from tone — territory no WX5 could reach with a single breath stream. Related module facts: system parameter 00 00 0B BREATH CONTROL NUMBER (BC/EXPRESSION) is the module-side counterpart of the WX5's CC2/CC11 choice, and per-voice 00 0A EXPRESSION MODE (BC/VOLUME) declares what each voice's expression follows — even these CCs' meaning is patch-level routing, matching the rows architecture below. Amended 2026-08-20 after a full day of hardware testing: CC7 dynamics is not always the right fit, so the volume row is now **toggleable** — off means no dynamics stream at all, and loudness is expected to come from a breath (CC2) or expression (CC11) curve row instead (both already stream any curve named after them), or from the module's own volume setting. The toggle is per container, default on.
- **Pitch bend is not simple transposition on this instrument.** It's channel-wide (irrelevant for a monophonic VL70-m, relevant once polyphonic synths are added — that will need an MPE-style per-note-channel approach). On many VL70-m voices it's programmed to also drive embouchure, not just pitch — check each target voice's manual comment rather than assume a flat mapping. Pitch Bend Sensitivity (RPN 0,0) needs to be set to match whatever range the curves expect; default is ±2 semitones, and the 14-bit bend value divided across that range is the real precision ceiling.
- **Full controller-to-parameter routing only exists on Custom (6 slots) and Internal (64 slots) voices.** The 256 factory presets have their routing fixed at whatever's documented in each voice's manual comment. Prototype against one well-documented, breath-oriented factory preset before building anything that assumes arbitrary curve-to-parameter routing.
- **CC assignments belong to the patch, not to Kala (rows architecture).** Settled 2026-08-19. The VL70-m stores per-voice CONTROL NO. assignments (Table 9's twelve element parameters: pressure, filter, amplitude, embouchure, tonguing, scream, breath noise, growl, throat formant, harmonic enhancer, damping, absorption — each off/CC 0–95/AT/VELOCITY/PB, plus per-element DEPTH and CURVE), so Nimus designs patches, assignments included, in VL-Wizard and on the module; Kala never writes the edit buffer at play start (this kills the Phase 5 restore-by-re-selecting-voice wart). The container becomes a declaration of the contract instead of an assigner: a fixed core (pitch via bend, channel, bend range, note on/off) plus rows — volume CC7 (dynamics, toggleable since 2026-08-20, default on), breath CC2 and expression CC11 (optional), the twelve element parameters (CC-assigned in the patch), and NRPN part offsets (filter cutoff/res, vibrato, EG times — no CC# needed). Each row: active toggle, CC#, resolution ms (element rows default 25 ms, part rows 12 ms — the Phase 4 measurements), and no-curve semantics (decided 2026-08-19): neutral sent once per active row at play start; a curve-carrying row streams its curve and sends its neutral at note end; a no-curve row sends nothing — the bake knows the whole piece, so end-resets are delta-skipped when the module is already resting. The neutral is itself per-row data (row.<name>.neutral, inspector-editable; defaults 64 offset-type, 127 expression) — the patch's DEPTH + MODE decide where "off" lives: symmetric ±DEPTH CENTER BASE rests at 64, one-directional patches at 0. Found on hardware 2026-08-19: throat formant (CC15) stayed at the curve's end value because the patch was not centered on 64. Per-row resetAtNoteEnd flag, default on for offset rows and off for expression, since the note-off reset makes the release tail play at neutral — audible for multiplier rows. Volume CC7 is exempt (dynamics always has data). Stop-mid-note keeps the data-driven close reset. Saved as a sounit named after the patch it matches; the name match is a human contract Kala cannot verify (possible later mitigation: Program Change + bank select field on the container). This delivers Phase 8's map-as-data early. Also noted for the contract: each part has Rcv toggles (Rcv EXPRESSION etc.) — a row only works if the part receives that CC.

## Roadmap

Eight phases, one at a time, each with its own test and its own stopping point. Don't start a phase without confirmation the previous one is done.

1. **Hello note** — hardcoded Note On/Off through an opened MIDI port, no score integration. Proves the wire works.
Phase 1 — Hello note. Prove the wire works before anything else touches the score. A hardcoded Note On at a fixed pitch, held a beat, then Note Off — triggered by a button, nothing wired to Kala's timeline yet. This is also where you make the one real implementation call this early: talking to Windows MIDI directly, or through a small library like RtMidi, since that choice shapes the dispatcher thread you'll build in Phase 3. Test: you hear the VL70-m answer. Celebrate: first sound Kala has ever put into real hardware.

2. **Static container** — minimal VL70-m container (MIDI-out port, pitch + breath input ports), driven by a real Note's static `pitchHz`, no curves. Proves the plumbing and Note On/Off timing against the timeline.
Phase 2 — A container that plays one static note. Build the actual VL70-m container type, minimal: one MIDI-out port, two input ports — pitch and breath — each fed a single static value pulled from a real Kala Note's pitchHz, no curves yet. This is where Note On/Off gets tied to actual note start and duration on the timeline, and where Pitch Bend Sensitivity gets set up, since turning Hz into a bend value requires knowing the configured range. (The exact container/port vocabulary here is where your sounit-builder spec would matter most — still worth sending when you get the chance.) Test: place a note on this container's variation in the score, hit play, correct pitch comes out. Celebrate: first note played from the actual score, even flat and static.

3. **Continuous baseline** — real pitch and dynamics curves, bake-then-dispatch built for real. Proves Kala can reproduce an actual gesture (glide, vibrato, ornament) faithfully.
Phase 3 — The real baseline: continuous pitch and breath. Now the curves, and where the bake-then-dispatch machinery gets built for real — a background pass that walks a note's pitch and dynamics curves, resamples at a chosen interval, and produces a timestamped event list, plus a lightweight dispatcher that walks that list in sync with the transport during playback. Given twenty years of proof this specific hardware handles sustained continuous breath and bend without strain, the risk here is entirely on Kala's side — getting the resampling and timing right — not the VL70-m's. Test: draw an actual gesture, a glide or a vibrato or a raga-style ornament, and hear it translate faithfully. Celebrate: the first moment it sounds like Kala playing the VL70-m, not a MIDI test file.

4. **Bandwidth ceiling test** — deliberately push several simultaneous NRPN streams at once, find the real number before building more ports around an assumption.
Phase 4 — Find the real ceiling, on purpose. Before adding more ports, deliberately push several simultaneous fast NRPN streams at once — not pitch and breath, which are already proven, but the expensive tier: filter, vibrato, a couple of element parameters, all moving quickly together. This is genuinely untested ground, since even a WX5 only ever drives two or three things continuously, never eight. The output is a real number — how many simultaneous streams, at what interval, before anything audibly lags — replacing a guess with an actual budget for everything that follows.

5. **Independent curves, stacked** — the actual goal. Two or three element-level parameters (ask Nimus which ones they've most wanted extra hands for) as ports, each with its own curve, all evolving independently on one sustained note.
Phase 5 — The actual target: independent curves, stacked. The phase the whole project is really for. Pick two or three element-level parameters — growl, throat formant, harmonic enhancer, damping, whichever you've most wanted extra hands for — and add them as ports, each driven by its own hand-drawn curve to start, no Modifiers needed yet. Test: one sustained note where several of these evolve independently and simultaneously in ways no live performance, WX5 or FCB1010, could ever produce. Celebrate: the actual thesis proven — not "Kala can talk to a synth" but "here's expressive territory this hardware has never reached before."

6. **Modifier hookup** — Envelope, Physics, and the rest of the Modifiers menu driving these ports through the existing connection combinators, instead of hand-drawn curves only.
Phase 6 — Hook up the Modifiers. Let Envelope, Physics/drift, and the rest of the Modifiers menu drive these ports through the same connection combinators you already use elsewhere, instead of hand-drawn curves only. Test: a physics or drift modifier driving something like damping or absorption in a way that feels organic rather than manually drawn. Celebrate: the MIDI container is now a first-class citizen of the sound-engine graph, not a special case bolted to the side.

7. ~~**Tab, canvas, inspector** — the dedicated MIDI authoring UI, built last, once the underlying graph behaves correctly headless.~~ **DROPPED 2026-08-21.** Nimus has all the UI needed to work with the VL70-m — the container, rows inspector, and canvas ports already live inside Kala's existing authoring surface (Phases 2–6). Its test (authoring a VL70-m instrument feels like authoring anything else in Kala) is already true.

8. **Beyond the VL70-m** — CC/NRPN map and polyphony ceiling become data the container reads, not hardcoded facts, so other synths can be defined the same way.
Phase 8 — Beyond the VL70-m. Turn the CC/NRPN map, port names, and the monophonic ceiling into data the container reads, rather than facts baked into code. Test: define a second, simpler synth's map and get a note out to different hardware without touching the container's core logic. Celebrate: "opens the door to other synths" — what you said in your very first message — actually delivered.

9. **Bake to audio** — the second half of the bake-then-dispatch decision: level-2 playback, "playback with simultaneous recording or baking". The module only exists in real time, so the bake pass plays a track once and records the audio interface input carrying the VL70-m; the recording attaches to the track and joins the rest of the pre-rendered audio for playback/save/load — exactly as the decision says it should.
Phase 9 — Bake to audio. A bake pass plays the transport once while recording the interface input the module feeds (UR22) into a WAV via a RtAudio duplex stream (same clock as the output callback — no new dependency; dr_wav already in-tree for writing). The recording attaches to the track as a clip: file path + start offset + gain/pan, mixed by the audio callback at the track's timeline position and included in the offline export. Alignment: the recorded onset auto-aligns to the first note-on in the baked span (the dispatcher already knows its exact time), with a manual nudge (ms) for the constant interface round-trip. Test: bake a track, then play the composition with the module disconnected or muted — the baked clip plays in sync with the internal tracks; export the composition to WAV and the VL70-m is in the file. Celebrate: the composition is self-contained — it plays anywhere, hardware or no hardware.



## How to work

- Wait for explicit go-ahead before writing any code, including for the very first phase.
- One phase at a time. Build → test → celebrate → repeat. Don't start the next phase in the same breath as finishing one.
- If something in "Decisions already made" turns out to be wrong once you're actually working against the hardware or the real sounit-builder spec, say so and explain why, rather than quietly working around it.

## Right now

Phase 1 (hello note) — done, tested 2026-08-18. "MIDI test" button in the score
window toolbar plus a "MIDI Setup" category in the Settings tab (Ctrl+3) with output
device selection, saved to QSettings. Hello note = breath CC2 + Note On A4 (500 ms)
through the configured port. First real test was via a Steinberg UR22mkII USB
interface into the VL70-m; note heard from the module's own output. (Returning the
VL70-m's audio into Kala's audio path is now Phase 9, bake to audio.)

Phase 2 (static container) — done, tested 2026-08-18. "VL70-m Out" container in the
Essential menu (blue): ports pitch/breath in, midiOut out (declarative); inspector
params midiChannel (1–16) and pitchBendRange (default ±2 st). Notes whose variation
graph contains it are baked at play start (breath CC2 = average dynamics, pitch bend
= pitchHz cents remainder vs nearest MIDI note, note on/off at note boundaries) and
dispatched by the audio callback in sync with the transport. RPN 0,0 bend sensitivity
set per channel at play start; All Notes Off + port close on stop. Verified: a Just
Intonation perfect fifth sounds true (bend working), dynamics map to loudness, and
the module's breathier tone at low breath comes through. Monophonic overlap logs a
conflict warning. Core code: audioengine.cpp bakeMidiEvents + callback dispatch,
midioutput.h/.cpp port helpers, track.cpp MIDI-only graph gating.

Phase 3 (continuous baseline) — done, tested 2026-08-18. Pitch and dynamics
curves resample into breath CC2 + pitch bend streams at the container param
midiUpdateIntervalMs (default 10 ms, inspector spinbox; bake-time only). Shared
applyVibrato() helper (vibrato.h) so the bake and the audio renderer produce the
same vibrato, baked into bend + breath. Per-note RPN 0,0 bend sensitivity: a
two-pass bake measures each note's real pitch excursion over its emission grid and
widens the range to cover it (max 24 st), replacing Phase 2's play-start
channel-wide RPN — wide glides stay continuous with no re-trigger. The MIDI note
number is fixed per note from the start pitch; semitone crossings ride the bend
wheel. Delta skip: unchanged bend/breath values are not re-sent; note start always
sends fresh values. Verified: saxophone voice responds, glides/vibrato translate
faithfully. Known artifact: huge pitch glides shift timbre because many VL70-m
voices route pitch bend to embouchure (voice data — check the voice's comment in
VL70mE2.md); mitigation is voice editing (VL-Wizard) or, later, counter-driving
embouchure via SysEx. Core code: audioengine.cpp bakeMidiEvents, vibrato.h
applyVibrato, kalamain.cpp populateVl70mInspector.

Phase 4 (bandwidth ceiling test) — done, tested 2026-08-18. Harness:
BandwidthTestDialog (Settings → MIDI Setup → "Bandwidth test…"; owns its
RtMidiOut, stops playback first, sustains A3 with a breath+bend baseline at
10 ms +600 B/s). Three routes, each with a ladder 1@50ms → 2@25 → 4@12 → 8@6 →
8@3 (1 ms step opt-in), manual mode with streams×interval for boundary probes,
audibility check per parameter, verdict buttons, measured B/s + overrun
counters per step. Message constructors in midioutput.h/.cpp (cc/nrpn/
parameterChange/vlDepthBytes) — reused by the Phase 5 bake. NRPN ships as three
3-byte CCs (RtMidi rejects >3-byte non-SysEx).

MEASURED CEILING (sax patch, custom voices, Patchman Turbo; UR22mkII; DIN leg
caps at 3125 B/s — steps above the cap measure the interface FIFO, not the
module, so only at/below-cap verdicts count):

- CC-assigned element modulation (SysEx assigns CONTROL NO. = CC13–20 + DEPTH
  127 once, then plain 3-byte CCs — the Phase 5 route): 2 streams @ 25 ms
  clean; 4 @ 25 ms very jagged; 4 @ 12 ms audible lag with 0 overruns
  (module-bound, reproduced twice); 8 @ 6 ms lag.
- NRPN part offsets (vibrato rate/depth, filter cutoff/res, EG times): clean
  through 4 streams @ 12 ms (~3.0 kB/s payload). 8 @ 6 and beyond drown in
  transport overruns.
- Direct SysEx DEPTH streaming: audibly verified (growl swells), ladder clean
  through 4 @ 12 ms; deeper steps unjudgeable (FIFO smoothing above the cap).

CONCLUSION: the module's scarce resource is element-parameter updates (physical
model recalculation), not MIDI bytes — part-level NRPN offsets are cheap,
element updates are expensive regardless of message encoding (CC lag at
1.6 kB/s < the DIN cap). Phase 5 budget: stack ~2–3 element curves at
≥ 25 ms per stream (2 @ 25 proven, 3 @ 25 untested, 4 @ 25 jagged), NRPN
part-curves free at up to 4 @ 12 ms concurrently. Per-port intervals are
justified by measurement, not guesswork. Architecture: assign-to-CC once per
voice (SysEx), stream cheap CCs; direct SysEx DEPTH as fallback if CC slots
run out. Voice edit buffer gets dirty from CC-assign/DEPTH runs — restore by
re-selecting the voice or power-cycling.

Phase 5 (independent curves, stacked) — built 2026-08-18, hardware test
pending (the rows rework below supersedes its mechanism before that test
matters much). Nimus picked embouchure + breath noise as the element pair,
plus filter cutoff/resonance as part offsets. The bake assigns
embouchure→CC13 and breathNoise→CC14 by writing SysEx CONTROL NO. + DEPTH
into the edit buffer at play start (restore by re-selecting the voice), then
streams them on the element tier (default 25 ms); filter cutoff/res go out
as NRPN part offsets (01 20 / 01 21, 12 ms); expression CC11 rides the cheap
tier.

Next: the rows rework (patch-owned CC assignments — see Decisions above).
Turn the container into fixed core + parameter rows with the per-row
inspector (active toggle / CC# / resolution ms), replace the hardcoded
CC13/CC14/NRPN bake blocks with data-driven emission, and save
patch-contract sounits named after their patches. Both blockers cleared 2026-08-19: the no-curve semantics are decided (see
Decisions above), and Nimus has given the go-ahead.

Rows rework: built and hardware-tested (see Decisions). 2026-08-20 additions
from a full day of hardware testing: (1) the volume row became toggleable
(default on; off = no dynamics stream, loudness from a breath/expression
curve row or the module's own volume — see Decisions); (2) MIDI dispatch
moved out of the audio callback — playback stuttered because the callback
flushed every due event as blocking midiOutShortMsg bursts (20-40 messages
at note starts). The bake is now serialized into WinMM MIDIEVENT buffers
(midistream.cpp buildMidiEventStream) and played by Windows midiStreamOut
through the configured port, started at the same instant as the transport.
The callback no longer touches MIDI at all; natural-end teardown waits a
100 ms grace (kMidiStreamEndGraceMs) then a queued trackPlaybackEnded →
stopTrackPlayback() runs the stop resets on the main thread. Device
resolved by RtMidi port index == WinMM device ID
(MidiOutput::configuredDeviceIndex). Hardware-tested 2026-08-20 — see the
test result below the correction.

Correction 2026-08-20 (before that hardware test ran): the first cut of
this serialized a format-0 **Standard MIDI File** and handed it to
midiStreamOut. That cannot work and would have read as a dead cable or a
wrong device ID — midiStreamOut does not parse MThd/MTrk, its buffer "contains
one or more MIDI events, each of which is defined by a MIDIEVENT structure"
{dwDeltaTime, dwStreamID, dwEvent}. Five defects fixed at once, all in
midistream.cpp: (1) SMF → MIDIEVENT records, MEVT_SHORTMSG for 1-3 byte
messages, MEVT_LONGMSG + DWORD padding for SysEx; (2) the missing
midiStreamRestart — midiStreamOpen leaves the device **paused**, so nothing
plays without it; (3) dwBytesRecorded was never set (output reads it for how
much to send); (4) the 1 ms tick rate now goes through midiStreamProperty
(MIDIPROP_TIMEDIV 1000 + MIDIPROP_TEMPO 1,000,000) — an embedded FF 51 tempo
meta event means nothing to the stream API, which otherwise defaults to
96 PPQN / 500,000 µs; (5) the device was opened twice (midiOutOpen +
midiStreamOpen on the same ID), which risks MMSYSERR_ALLOCATED on
exclusive-access drivers — now only the stream is opened and HMIDISTRM is
cast to HMIDIOUT for the midiOut* calls. Also new: midiStreamOut caps one
buffer at 64K (~5400 short events, ~27 s of a 2-stream 10 ms bake), so the
stream is split at record boundaries into ≤48 KB chunks, all prepared and
queued before the restart; deltas stay correct across splits because the
stream clock runs continuously through queued buffers. Teardown is
midiStreamStop → midiOutReset (hands back queued buffers) → stop messages →
unprepare each header → midiStreamClose.

HARDWARE TEST 2026-08-20 — passed on all three counts, the stream rework is
done:

- **1 min 35 s piece, no stutter, no drift.** That length crosses several
  48 KB chunk boundaries, so the one part of the design that was reasoning
  from the docs rather than from measurement — deltas carrying across queued
  buffers on a continuous stream clock — is now confirmed empirically. The
  callback-dispatch stutter that motivated the whole rework is gone.
- **Hardware and internal audio in perfect sync.** The same track content
  copied to a second track with a regular Kala sounit, both played together:
  no audible offset over the full length. Confirms the stream clock and the
  transport really do start together (session opened microseconds before
  useTrackPlayback=true) and that the two clocks don't diverge — the risk
  the bake-then-dispatch model was designed around.
- **Maqam Hijaz, intonation perfect.** The pitch-bend path holds for
  microtonal writing, not just 12-TET — the cents-remainder-vs-nearest-MIDI-
  note bend plus per-note RPN range reproduces a non-equal-tempered scale
  accurately on real hardware. Notable because pitch bend was the part of
  this feature with the most hedging in the decisions above (14-bit
  precision ceiling, bend-driving-embouchure on some voices).

Phase 6 (modifier hookup) — done, hardware-tested 2026-08-21. Nimus:
"the vl70m is alive and breathing (literally)".
Modifier containers now drive the VL70-m container's row input ports through
the same connection combinators as the internal graph. Precedence:
connection wins — a connected row streams the graph value; an unconnected
active row keeps the named-curve path (Phase 5 output byte-identical).
SounitGraph grew isMidiPortConnected()/getMidiPortValue(): the value reader
folds the row port's cached connections through isSourceActive +
applyConnectionFunction with base 0.5 (row ports have no static parameter;
0.5 pivots modulate at CC 64 = the row neutral; passthrough maps an Envelope
0-1 to CC 0-127 exactly like the curve path). generateSample's validity
early-return now also lets MIDI-only graphs execute their modifier subgraph.
The bake walks each connected note at audio rate on a cloned graph
(clone + reset(isLegato) + per-sample generateSample mirroring
Track::renderNoteImpl, including the scoreCurveValues assembly), row grid
ticks as sampling points, post-loop flush for the endMs tick, delta-skip and
lastSentBake/end-resets shared with the curve path. The pitch port stays
note-curve + vibrato driven (a connection to it logs one warning per bake).
Known behavior: deactivating a row does not prune its canvas connections
(revive-on-reactivate is silent; sounit reload drops them); mixed
audio+MIDI graphs walk the whole cloned chain (cost parity with the audio
pre-render, timing logged per note). Test sounit per plan: Drift Engine →
damping (modulate, weight ~0.5), Envelope Engine → Physics targetValue →
Physics currentValue → absorption (passthrough), plus a hand-drawn
embouchure curve on the same note for the curve+walk coexistence check.

Test result: the modifier-driven rows breathe organically on the module
(the literal Phase 6 test). Two bugs found and fixed along the way
(2026-08-21, both in the rows rework, first exercised by Phase 6):
(1) `Container::setInputPorts` rebuilt port circles that were never
shown under an already-visible container and positioned them from stale
label geometry — row toggles in the inspector made the ports disappear;
fixed with circle->show(), explicit layout invalidation/activation with
a visibility-dependent order, a deferred reposition, and a
QEvent::LayoutRequest hook in Container::event. (2) The score canvas
"Show curves" dropdown listed all 22 row curves regardless of active
rows; it now follows the active rows live (canvas removeExpressiveCurveName
+ sync in the parameterChanged hook + variation canvases wired into the
score canvas refresh). Removal is non-destructive — drawn curves stay on
the notes and reappear on re-activation. Extended 2026-08-21 to be
connection-aware: rows whose port has an incoming Modifier connection also
leave the selector (connection wins in the bake, so a drawn curve there is
dead), with one exception — an Envelope Engine with followDynamics reading
the row's curve name keeps it listed. Sync fires on parameterChanged and
graphChanged (live on connect/disconnect/undo, correct after sounit load). (3) Crash on play with a Modifier
connection: getMidiPortValue used QMap's CONST operator[] which returns a
ProcessorData BY VALUE — the temporary's destructor deleted the real
processor objects (shallow-copied raw owning pointers), corrupting the
walk. Fixed with constFind (never index a QMap of owning raw pointers in a
const method). Reproduced + verified with a headless repro that drives
bakeMidiEvents directly; confirmed by Nimus 2026-08-21 — no crash, walk
verified from both the sound-engine canvas and the score canvas ("tigedou"). Authoring note confirmed on the way: Drift's
output is a ~1.0 detuning multiplier, so a Drift→row connection saturates
at CC 127 under passthrough or heavy modulate weight — use small modulate
weights (~0.05-0.15) or an Envelope/LFO/Physics source for full-range row
motion.

Phase 7 (dedicated MIDI authoring UI) — dropped 2026-08-21; Nimus has all
the UI needed, the container already lives in Kala's existing surface.

Phase 9 (bake to audio) — built 2026-08-21, hardware test pending. New:
AudioCapture (own RtAudio input-only stream, ring buffer + writer thread,
f32 WAV via dr_wav, input device list, onset/last-signal analysis);
TrackClip on Track (filePath + auto-aligned offsetMs + manualNudgeMs +
durationMs + gain, saved in the project JSON; PCM cached per playback/
export pass by prepareClipForPlayback, mixed inside Track::getMixedBuffer
so the live callback and offline export both include it automatically;
getRenderedEndTimeMs extends with the clip end); "Bake" button in the
score window toolbar → BakeDialog (target track, input device, stereo/
input1/input2, WAV path) → capture starts, then the normal playback path;
stopPlayback finalizes the capture, aligns the recording's first sound to
the first VL70-m note-on at/after the transport start, trims to last
signal + 500 ms tail pad, attaches the clip.

Alignment reworked 2026-08-23 after Nimus's hybrid-piece test (first
bake on a real two-voice piece was ~11 s off). Three fixes: (1) the
"first note" was the first MIDI-out note in LIST order - notes are
stored in drawing order, not time order, so it now takes the earliest
note at/after the transport start; (2) the onset threshold was 20% of
the file's peak, which fires well into soft attacks (the tenor patch
crossed 20% ~300 ms after the attack began) - the threshold is now a
fixed ~-40 dBFS with a 50 ms scan skip (the WinMM stream-open click
region) and a persistence rule (50 ms window, 60% above) so a click is
never counted as signal, with the old 20%-of-peak single crossing kept
as a fallback; (3) the recording's pre-roll is now TRIMMED at clip load
(clip.onsetMs, new field) instead of being left in with a compensating
offset - the clip's offsetMs points straight at the first note, the
pre-roll and the stream-open click are gone, and the clip no longer
needs negative offsets. Verified against the actual Kala no 19 bake
files (envelope analysis) before the code change.

Second alignment round, same day, after Nimus's re-bake test (the
exported baked track was ~19 s short and the clip played ahead). Two
more fixes: (1) the clip PCM cache is now RATE-AWARE (Track::
m_clipPcmRate) - live playback builds it at the device rate (44.1 kHz
on the UR22) and the export at the composition rate (48 kHz); before,
the export reused the 44.1 kHz cache through the 48 kHz mix, so the
clip played 8.8% fast and ran out ~18 s early. Verified against the
actual files: the export's final note (197-199 s) matched the
recording's real tail (214-217 s) through the 1.0884 mapping. (2) Onset
detection now runs on a short-block RMS envelope with a threshold
derived from the quiet head's noise floor - the fixed -40 dBFS +
persistence detector fired 344 ms late on the sax's soft first note
(the attack spends its first hundreds of ms below -40 dBFS) and shifted
the whole piece early; the RMS detector lands within ~10 ms of the true
attack (179.6 ms vs 186 ms measured on the real bake). Re-bake needed
once for the clip made under the old detector.

Bug fixed same day before the hardware test: first run hit
"RtApi::getDeviceInfo: deviceId argument not found" - the dialog passed a
device list INDEX from one RtAudio instance into a second instance's
getDeviceInfo. RtAudio WASAPI assigns arbitrary per-instance IDs and can
transiently drop devices whose probe fails (probeDevices wipes the whole
list on its exit error path), so indices are not stable across instances.
Devices are now selected by NAME (stable) and resolved on the instance
that opens the stream, with one retry on a fresh instance and one retry
in listInputDevices for the probe wipe.

Second failure same day: the bake-time probe still wiped - "no audio input
devices found" even though Audacity records the UR22 fine (Nimus verified).
RtAudio's WASAPI probeDevices clears its whole device list when a device
fails to probe, and on this machine that happens persistently at bake time
(the engine's own instance survives because it probed once at startup and
caches forever). RtAudio was dropped for capture; AudioCapture now uses
**WinMM waveIn** directly - the same driver stack as the MIDI path, the
same enumeration Audacity's MME mode uses, waveInGetNumDevs cannot wipe.
Trade: 16-bit PCM WAVs instead of 32-bit float (fine for a mix element).
WinMM state lives behind an impl pointer (moc'd header stays Windows-free);
3 x 16 KB buffers, callback pushes s16 pairs to a queue drained by the
writer thread into dr_wav; rate ladder composition rate -> 48k -> 44.1k,
2ch -> 1ch (mono upmixed).

Freeze (same day, Nimus's request after the bake+export hardware test
passed): a track with a clip no longer sends MIDI during playback - the
clip replaces it, freeing the module for the NEXT track's bake (overdub
stacking, so the mono module becomes polyphonic across baked tracks).
bakeMidiEvents skips frozen tracks (no notes, no reset rows, no overlap
warnings); the bake pass exempts its target track via forceMidiTrack
(playFromTracks third param, threaded from ScoreCanvasWindow::startPlayback),
otherwise re-baking would record silence. BakeDialog shows the selected
track's clip state and has a "Clear clip" button to return a track to
live MIDI.

Freeze override (2026-08-23, Nimus's request after the hybrid-piece
test): a baked track has a small checkable button in its mixer column
("Bake" = play the recording, "VL" = play the VL70-m live again) so the
user can A/B the module against the bake without clearing the clip.
TrackClip.liveMidi is saved in the project JSON (default false = frozen,
unchanged behaviour). When live, the clip is not mixed, it does not
extend the track's rendered end, and bakeMidiEvents bakes the track's
MIDI again (the mono-module overlap warning applies if other live MIDI
plays at the same time). Track::setClipLiveMidi emits clipChanged so the
mixer rebuilds; re-baking, clearing or toggling all refresh the button.

Mixer polish (same day): baked tracks also get a nudge control under the
toggle (TrackClip.manualNudgeMs, 10 ms steps, positive = later, saved in
the project - the fine trim for taste; the field existed since Phase 9
but had no UI). First attempt was a spinbox, replaced with two explicit
auto-repeat buttons (earlier/later) around a value label - the spinbox's
arrow subcontrols were too small to click in the narrow column and the
up-arrow's hit area didn't line up with the drawn arrow. And the bake
result message now reports the recording's peak in dBFS with a hint
below -20 dB / above -1 dB, so the interface input gain can be dialed in
without round-tripping through Audacity (Nimus's gain trial-and-error).

Bake filenames (same day, Nimus's request): the default is now
"<project>-bake-<N>.wav" with the next free number in the Music folder,
so each bake keeps its own file and save/reload finds every clip; a
re-bake never overwrites an earlier take. Illegal filename characters in
the project name are replaced with '-'.

Bake target default (2026-08-24, tested same day): the dialog's "Attach
to track" combo now defaults to the score's ACTIVE track when that track
is a VL70-m track, falling back to the first VL70-m track as before.
Nimus hit the trap with two VL70-m tracks: the combo still pointed at
track 1 (already baked, frozen, showing "Bake" in its mixer column), so
the bake exempted IT via forceMidiTrack while track 2 - unbaked, so not
frozen - also played live. Both parts sounded at once and the recording
would have replaced track 1's clip. Nothing was broken in the freeze
logic; the target simply wasn't the selected track. Two guards:
the active-track default (scorecanvaswindow.cpp onBakeClicked) and an
amber bold clip-status line in BakeDialog when the target already has a
take ("this pass REPLACES that recording") instead of the old grey note.
Also made tracksList index-aligned with trackManager (it skipped nulls
while firstMidiTrack used the manager's index, and the combo index feeds
straight back into trackManager->getTrack() as the capture target).

Phase 9 (bake to audio) — DONE, hardware-tested 2026-08-21. Nimus:
"Tears of joy! I now have as many vl70m as I want!!!!!"

The whole arc, as one story. The very first settled decision in this
brief said it: level-2 playback — record the module while the transport
plays, then add the recording "to the rest of the pre-rendered audio for
playback/save/load". That is exactly what happened, in four moves:

1. **Bake** — the pass records the interface input carrying the module
   into a WAV (WinMM waveIn; the two RtAudio failures above are why) and
   attaches it to the track as a clip, auto-aligned to the first VL70-m
   note-on of the span. The clip mixes through Track::getMixedBuffer —
   the one mix point — so live playback and offline export both include
   it with no special cases.
2. **Freeze** — a baked track stops sending MIDI; its clip replaces it.
   The module is now free.
3. **Overdub stacking** — bake the next VL70-m track while the frozen
   ones play from their clips; the bake pass exempts its own target
   (forceMidiTrack) so the module still sounds for the take. Repeat.
4. **The mono module, polyphonic** — play the stacked clips together:
   as many VL70-m parts as there are tracks, in sync, self-contained.

Test results (Nimus, same day): bake + export verified first, then the
overdub test — multiple baked VL70-m tracks stacked and played together —
passed on all counts: sync held across takes (per-take onset alignment +
numbered files), the export contains the full stack. Celebrate: the
composition is now self-contained — it plays anywhere, hardware or no
hardware — and the instrument Kala was built around has become an
ensemble.

Known behaviors: baked audio is a snapshot (re-bake after edits); each
take keeps its own "<project>-bake-<N>.wav" (nothing is overwritten);
the project stores absolute WAV paths (moving the files breaks the
clips); "Clear clip" in the Bake dialog returns a track to live MIDI.
The 16-bit capture is the one compromise of the waveIn backend.

Help documentation — DONE 2026-10-07. New help/vl70m-midi.html covers
the whole integration (setup, container, parameter rows, curves,
modifier connections, pitch/timing, bandwidth budget, bake, freeze +
overdub, known behaviors), wired into the help TOC with section
children, a "Bake VL70-m Track" entry under Dialogs, and a
container-to-file map entry so the container's help button lands there.
settings.html gained a MIDI Setup section; dialogs.html gained a Bake
dialog section + access-summary row.

Two module tools added 2026-12-07, both in the VL70-m Out inspector:

**Scale Tuning** (Module Tuning → Scale Tuning…) — ports the
minimum-black-key "C versions" of matricks (TuningScales.cs) to Kala's
own 58-scale library. `vl70mtuningdialog` runs the mode-rotation ×
n-key-subset search (fewest black keys, original mode on ties, then
worst/total bend; all offsets inside ±64¢), shows the key map, and sends
the 12 `SCALE TUNING` parameters (address `08 00 41..4C`, value
`0x40+cents`) 50 ms apart on the configured output. Selection is not
stored or resent. The list is a key map: degree i is played on the i-th
key of the map (e.g. Hijaz JI = C C♯ E F G G♯ B), and unused keys stay
12-ET — playing a plain C scale on a 5-limit tuning therefore sounds
near-ET. Equal Temperament is the reset. Kala's playback bends against
12-ET, so non-ET tuning stacks with it; reset before playing a score.

**Record MIDI** (Record Performance → Record MIDI…) — the inverse of the
bake, capturing the module's MIDI output as notes:
`midiinput` (RtMidiIn, timestamps on a monotonic clock),
`vl70mrecorddialog` (take dialog, transport integration, target mute,
loop guard, one undoable `AddNotesCommand`), `vl70mtakeconverter`
(pure conversion). Settings → MIDI Setup gained an Input device.
Conversion: note on/off pairs (mono: a new note-on closes the previous;
note-offs matched by note number so the WX5's late previous-note off
cannot truncate a legato note), key pitch mapped by a selectable
<em>Pitch mapping</em>, three modes: the default is **white-key degrees**
— C→degree 1, D→2, E→3, F→4, G→5, A→6, B→7, with the project scale
supplying the exact pitches in the played key's octave (black keys snap
to the nearest project-scale degree). This is the WX5 "C version" rule
Nimus asked for after the first clean legato take: project-JI snapping
collapsed B/C and E/F pairs into the same degrees, so every played note
became a degree name. The alternatives are a **Scale Tuning entry's key
map** (key 12-ET pitch + degree offset, so the JI/maqam cents are
reconstructed; unused keys stay 12-ET — use this for the
third-dropdown black-key playing) and a **project-scale snap**. The
tuning algorithm now lives in `vl70mtuning.h/.cpp`, shared by both
dialogs; Scale Tuning saves the last sent entry (scaleId + modeStart) in
QSettings and every entry is available in the recorder's combo. Bend is
rebased onto the mapped pitch as a pitch curve. **CC2 (WX5 breath)
becomes the note's dynamics curve** — breath is the amplitude source on
this performance; CC7 is only a fallback when a note has no breath
data, velocity last. The breath row still gets its CC2 named curve, so
playback streams the real breath; turn the volume (CC7) row OFF for
breath-driven patches or amplitude doubles (confirmed on hardware).
Other active CC rows → named expressive curves; NRPN rows skipped.
`playbackStopped()` was added to ScoreCanvasWindow;
`getPlaybackStartPosition()` exposes the anchor. The take is one undo
step; no count-in or auto-quantize.

Legato handling (added same day after the first hardware take): the WX5
sends the previous note's off AFTER the new note-on. The converter
matches note-offs by note number (a stale off no longer truncates the
new note) and marks a note that begins while the previous is held as
`Note::legato`. `Track::legatoConnects` is now public and shared; the
VL70-m bake iterates a start-time-ordered MIDI note list and, when the
next note is a legato continuation, suppresses end-row resets and
delays the current note-off by 5 ms. The next note-on goes out first,
then the old note-off — exactly the WX5 ordering, so the module legatos
without re-attack (omitting the old off entirely was tried first and
left artifacts). A real note-off before the next note-on records a
detached (re-attacked) note. `linkedAsLegato` is deliberately NOT set
(that flag is the UI Link-as-Legato group marker; `legato` is the
articulation the renderer/bake obey).

**Hardware test 2026-12-07 (Nimus):** the whole loop works — tune the
module, record a WX5 legato phrase with breath→dynamics and white-key
degree pitch mapping, then play it back through a sounit. Verdict: "All
working now... it worked wonderfully!" Future interest (not planned):
real-time playing through Kala.

**Live monitor 2026-12-17 (built, not yet hardware-tested):** while
recording through the VL70-m, Nimus could not hear the tuning Kala will
actually record because the module's fingering/key-map sound differs from
the recorder's pitch mapping. Added live monitoring in the Record VL70-m
MIDI dialog ("Hear live through Kala while you play" + Monitor voice):
- `AudioEngine` live voices in the audio callback: a pure-sine reference
  (default; pitch follows the same Pitch mapping/Bend range as the take,
  breath CC2 drives volume with velocity/CC7 fallbacks) or the target
  track's sounit (2 pre-cloned `SounitGraph` voices via
  `SounitGraph::clone()`, swapped under `m_liveMutex`; legato note-on
  reuses the held voice with `reset(true)`; virtual progress holds at 0.5,
  ramps 0→0.5 in 120 ms and 0.5→1 in 150 ms on note-off, then tailMode if
  the graph has a tail). `generateSampleLive()` is a no-score-curve variant
  of `generateSample()` (Dynamics only, stored in place — no per-sample
  container copy in the callback).
- MIDI events flow from the RtMidi callback straight into a lock-free SPSC
  ring (`AudioEngine::pushLiveMidiEvent`) — no UI-thread hop. The dialog
  builds a 128-entry pitch table (same mapPitch logic as the take:
  white-key degrees / tuning entry / project-scale snap, quiet snap helper
  avoids the per-call logging) and refreshes it on a 40 ms timer as the
  transport crosses scale changes.
- Dialog: monitor works before and during a take; `MidiInputRecorder`
  gained `setEventSink` (callback-thread live feed) and `setCapturing`
  (monitor-only listening stores no events; capture toggles only for the
  take). Monitor keeps the port open across takes; unchecking/closing
  releases the engine voices and the port.
- Scope caveat: live graphs assume containers aren't edited while
  monitoring; no voice meter/polyphony/stealing UI yet. Sine is the
  tuning-check path; sounit monitoring is best-effort for simple graphs
  (progress-driven model envelopes are approximated by the virtual
  progress ramp).
- **Breath response fix (2026-12-17, after first WX5 test):** Nimus heard
  soft playing as near-silent/uniform and attacks as sudden pops. Fixes:
  dynamics/bend now track continuously even while no voice sounds (a soft
  note no longer starts from the previous note's stale level), breath
  CC2 (and CC7 fallback) goes through a sqrt perceptual curve (low breath
  lifted; full-breath peak unchanged), velocity fallback floor removed,
  dynamics smoothing asymmetric 20 ms rise / 40 ms fall, sine gate 10 ms
  attack / 30 ms release, graph-voice virtual progress attack 120 → 350
  ms (less abrupt model envelopes).
- **Note start fix 2026-12-17 (round 2, Nimus: "don't use note-on to start
  the note — breath starts it, note-on only sets the pitch"):** note-on no
  longer produces any sound by itself; velocity fallback removed entirely
  (target is breath CC2 or CC7, else silence). Each voice has its own
  breath level `dyn`, reset to 0 on a fresh note-on and following the
  breath curve (35 ms attack smoothing) — so a fresh note swells in from
  zero with breath instead of jumping to the current breath level; legato
  reuses the held voice and keeps its level. Globally tracked dynamics
  removed (per-voice), only bend keeps tracking while idle.
- **Breath sensitivity + sustain fix (2026-12-17, round 3, Nimus: "not
  sensitive enough — need a lot of breath to generate a note, and it cuts
  off before my softer breath sustain"):** dialog gained a **Breath
  sensitivity** spinbox (0.25–4.0, default 1.5, persisted as
  `vl70m/monitorBreathSensitivity`); live breath curve is
  `breathNorm ^ (0.5 / sensitivity)` (0.5 = linear, 1.0 = old sqrt, higher
  = soft breath louder; full-breath peak unchanged). Note-off no longer
  cuts a sounding note while breath is still above a floor (CC2 ≈ 1):
  `kLiveBreathFloor` — the controller's own note-off threshold sits above
  a soft sustain, so the breath reaching rest now ends the note (CC2
  handler releases all held voices at/below the floor). Note-off still
  releases immediately when no breath has been seen or breath is at rest.
- **Sensitivity scale + recorded legato curves (2026-12-17, round 4):**
  Nimus needed the minimum sensitivity (0.25 = squared curve) — the scale
  was recalibrated so exponent = 1/sensitivity (0.5 = squared, 1.0 =
  linear, 2.0 = sqrt, 4.0 = fourth root; range still 0.25–4.0, so room
  below 0.5 now exists). Saved QSettings values are doubled once
  (`vl70m/monitorBreathSensitivityV2` marker); dialog default 1.0.
  **Take legato curves:** right after recording, the WX5 take forms legato
  chains and the canvas/renderer use the derived `defaultLegatoCurve`
  (members sampled at 25%) — the recorded breath nuances were hidden until
  a nudge/shrink broke the links. `vl70mtakeconverter` now materializes a
  phrase-wide legato curve from the recorded per-note dynamics curves
  (laid end-to-end on the chain timeline) and stores it on every chain
  member, so playback and display keep the breath exactly from the start;
  unlink still restores per-note curves unchanged.
- **Empty-score monitor fix (2026-12-18, Nimus: live tuning stuck at
  the start while recording):** with an empty score `play()` returns
  early without starting the transport, so `isTransportPlaying()` stayed
  false and `updateLivePitchTable()` kept reading the scale at
  `getPlaybackStartPosition()`. While recording, the pitch table now
  follows the take's own clock (`m_transportStartMs + elapsed since
  m_t0Ns` — the same basis `buildNotes()` maps notes on), so the monitor
  tracks modulations whether or not the transport runs.
