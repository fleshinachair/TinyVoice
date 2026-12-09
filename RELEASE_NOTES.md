# TinyVoice v1.6.0 — Public Preview (Beta)

A vocal sound-design box for Ableton Move, as a [Schwung](https://github.com/charlesvestal/schwung) audio FX module (module id `tinyvoice`, library `tinyvoice.so`, archive `TinyVoice.tar.gz`). Sing or talk into the Move and put the voice through one of **five engines**, chosen on the Mode page or from the Remote UI's tabs.

## New in 1.6.0

- **A fifth engine: Spectral.** A vocoder with a synth carrier: your voice's spectral envelope is put on one of 15 synth Characters (Natural, Synthetic, Texture), retuned to a scale, in up to four-voice harmony (intervals, or play the notes from the pads), frozen or re-snapshotted on the beat grid. It has a 30-band EQ and movement (LFOs, drawn curves, followers and macros routed onto its controls). 20 presets ship in its **Default** bank, and it gets banks of your own in the Remote UI like Resynth and Mangler. Spectral is inspired by Minimal Audio's **Evoke** and accepts its presets: if you own Evoke, `scripts/import_evoke.py` converts your own preset library into Spectral banks (movement included; the effects rack doesn't carry over) and `scripts/deploy_evoke_presets.sh` installs them on the Move. This runs on a computer; the Remote UI doesn't import Evoke files yet. No Evoke presets are included.
- **One key and scale per slot.** Key and Scale turned in the Vocoder, Resynth or Spectral carry to the other two, so switching engine keeps the song's key.
- **Louder output that sits with your synths.** The engines used to land well under a synth track. The output now gets +6 dB into a look-ahead limiter at −1 dBFS, and Auto Level holds soft and loud singing at a similar level. **Leave the track volume at 0 dB**: turned up, the Move clips after the module.
- **Resynth and Mangler release naturally.** A note cut off by a gating mic ends on a short tail instead of stopping dead.
- **Steadier with a real mic:** the voice gate holds through soft endings, and pitch tracking is more robust.
- **Licensed GPL-3.0.** The licence text is in the repo and in the archive.

## The five engines

| Engine | What it is |
|---|---|
| **Vocoder** | 13 modes: Robot, Snap, Chords, Prism, Tape, Nightcall, Scream, Dalek, HardTune, Harmony, Walkie, Morph, Double. Five knobs per mode on three pages. |
| **Synth Voice** | Gives your synth a voice: a bass, pad or stab through four vowel formants (A E I O U) so it talks and sings; it works on a voice to some extent. Eight knobs, six presets. |
| **Resynth** | Hard tuning and harmonic resynthesis, with a wavetable synth, filter, widen and warble. 30 presets, Bank page, Note mode on the pads. |
| **Mangler** | A multi-voice pitch and formant shifter with chords from the pads. 21 presets. |
| **Spectral** | A vocoder with 15 synth Characters, four-voice harmony, Freeze on the beat, EQ and movement. 20 presets, MIDI Pads play the voices. |

There is no built-in delay or reverb: use the chain's own effects after TinyVoice. The [README](README.md) is the short tour; the [guide](docs/guide.md) covers the Vocoder and Synth Voice in full, and [docs/resynth.md](docs/resynth.md), [docs/mangler.md](docs/mangler.md) and [docs/spectral.md](docs/spectral.md) the other engines.

## Performance

One allocation when the module is created, none while audio runs. Measured on a Move per 128-frame block (of the 2.9 ms block the module has about 1.0 ms): Synth Voice about 0.12 ms, the vocoder modes 0.1–0.55 ms, Resynth about 0.6 ms, Mangler with 16 voices about 0.56 ms, Spectral with four voices about 0.8 ms. The C builds with `-Wall -Wextra -Werror -pedantic` and the host suite (millions of checks) is clean under UBSan.

## Install

```bash
ssh ableton@move.local "tar -C /data/UserData/schwung/modules/audio_fx -xzf - && chmod 755 /data/UserData/schwung/modules/audio_fx/tinyvoice/tinyvoice.so" < TinyVoice.tar.gz
ssh ableton@move.local "nohup /data/UserData/schwung/restart-move.sh >/dev/null 2>&1 &"
```

Then add **TinyVoice** as an audio FX in a slot, after a sound source such as Line In (the Move's built-in mic works through Line In). Your own banks from 1.5 are kept.

## Known limitations

This is a public preview. It was tuned on synthetic voices, tones and a built-in mic, and checked on a Move with the on-device smoke test, but not judged by ear across many singers. Spectral is the newest and has had the least listening. Headsets, external mics and routing other tracks into TinyVoice are untested. Key and Scale are shared across the engines but don't follow Move's project. See the README's [Known limitations](README.md#known-limitations).

---

## Fixed in 1.5.1

- **The Bank page on the Move works.** Turning the Bank knob did nothing (the Move sends the value as a fraction, which was rejected), so Resynth and Mangler stayed on whatever bank was loaded, usually Imported. Bank is a list again: it shows this engine's banks, your own included, and picking one switches the Presets page to it.
- The Remote UI is unchanged, and the Move's Looper Save, banks and presets are as in 1.5.0. This build also carries the Remote UI wording that names Baby Audio Humanoid (`.baby`) and Devious Machines PitchMonster (`.preset`) as the sources of importable presets, which the 1.5.0 download did not have.

## New in 1.5.0

- **Two new engines.**
  - **Resynth:** hard tuning and harmonic resynthesis. The voice is re-built from its harmonics with a wavetable synth, a filter, widen and warble, tuned from a scale or from the pads. 30 presets ship in a **Default** bank.
  - **Mangler:** a multi-voice pitch and formant shifter. Up to 16 voices with unison and spread, chords from the held pads, a filter, granular or other shift modes. 21 presets ship in its **Default** bank, including choirs and male-to-female / female-to-male voices.
- **Voice FX is now Synth Voice** (same engine, same six presets): it is about giving a synth a voice, and works on voices to some extent.
- **A Remote UI** with every control of the active engine at once, live both ways with the Move: open Schwung's manager, go to Modules → TinyVoice and press **Open web UI**.
- **Your own banks** for Resynth and Mangler, managed from the Remote UI: make, rename and delete banks, import presets into one, save the current sound into one, remove a preset. Banks live in `/data/UserData/schwung/tinyvoice-banks/` so reinstalling keeps them, and the Move's **Bank** page only picks. Each engine sees only its own banks.
- **Import presets from the plugins they are inspired by**: Resynth is inspired by Baby Audio Humanoid and takes its `.baby` presets, Mangler by Devious Machines PitchMonster and takes its `.preset` files. If you own either plugin, pick or drop your own preset files into the Remote UI and they are converted in the browser. None of those presets are included in TinyVoice.
- **Looper** (was Freeze): separate Rec and Loop on a Looper page, a 16 s take bar-aligned to the transport, on every engine. **Save** keeps one round of the looped, processed sound as a 16-bit stereo WAV in the Move's sample library (`Samples/TinyVoice`), named for its bars and tempo (`TinyVoice Loop 001 - 2 bars 120 bpm.wav`): click the Save knob on the Looper page (it is a trigger: the cell reads SAVE, then DONE or FAIL), or press the button in the Remote UI.
- **A real sung Demo** (a recorded phrase, credited in [CREDITS.md](CREDITS.md)) that tours each engine.
- **On-screen help** for all four engines.
