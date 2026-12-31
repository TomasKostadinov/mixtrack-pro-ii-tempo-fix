# Mixtrack Pro II Fader Fix

[Download the Windows EXE](https://raw.githubusercontent.com/TomasKostadinov/mixtrack-pro-ii-tempo-fix/main/MixtrackTempoFix.exe) · Windows 11 x64 · Serato DJ Pro · Unsigned

One Numark Mixtrack Pro II showed **−2.3%** at the left tempo fader’s physical zero on two computers. Both ends worked, but the center sent MIDI 78–79 instead of 64. This app learns your fader positions, corrects the MIDI values while you play and leaves the controller firmware alone.

## Start

1. Save any custom MIDI mapping, close Serato and connect the controller.
2. Run `MixtrackTempoFix.exe`. It uses [Windows MIDI Services](https://github.com/microsoft/MIDI) for shared input and the **Fader Send → Fader Return** port pair. It installs the presets and starts Serato. Leave it running until Serato exits.
3. If prompted, or when upgrading from the original left-only version, open **Setup → MIDI**. Select the Mixtrack, check **Allow Serato Hardware Remapping**, enable **Fader Return**, select **Mixtrack Fader Fix** and click **Load**. The optional **Mixtrack Tempo Only** preset keeps the mixer on its original mapping.

## Calibrate

Pause both decks, turn the master down and disable Sync. Select a fader in the app, click **Calibrate** and follow the prompts. Hold each position for about two seconds until the prompt changes. If you start at the requested end, move away slightly and return.

| Fader | Movement | MIDI CC in → out |
| --- | --- | --- |
| Left tempo | Top → zero → bottom → zero | 13 → 117 |
| Right tempo | Top → zero → bottom → zero | 14 → 118 |
| Left volume / gain | Top → bottom | 22 → 114 |
| Right volume / gain | Top → bottom | 7 → 115 |
| Crossfader | Left → center → right → center | 10 → 116 |

[Channel Gain A/B](https://support.serato.com/hc/en-us/articles/17935516527375-Numark-Mixtrack-Pro-II-Quickstart-Guide) are the two channel volume faders on this model. Their ranges scale linearly. Tempo and crossfader calibration also measures the center from both directions. If the readings differ by more than three MIDI steps, the app asks you to repeat the measurement.

Each fader starts with a linear range. Calibrate only the faders that need correction, including the left tempo fader if upgrading. Each successful calibration saves automatically for your Windows account. The selected fader pauses its output during measurement. Other faders keep working. **Cancel** keeps the previous calibration. **Reset fader** clears just the selected range. Recalibrate when switching controllers.

**Check before playing.** At ±8%, verify −8%, 0.0% and +8% on each tempo fader. Check channel cutoffs and crossfade direction at low volume. If a fader cannot reach either end range (raw 0–31 and 96–127) or jumps erratically, calibration may fail.

## Restore

**Undo mapping** restores the MIDI preferences the app changed if they still match its backup. For manual setup, reload your previous preset and restore the previous remapping setting. Presets remain in `Music\_Serato_\MIDI\xml`. Calibrations and the automatic settings backup live under `HKCU\Software\MixtrackFaderFix`.

## Build and test

Put [Zig 0.14.1](https://ziglang.org/download/#release-0.14.1) on your PATH. From the repository root run `.\build.cmd` on Windows or `sh build.cmd` on macOS or Linux. Both build the Windows EXE with both XML presets embedded. If you edit a preset, back up and rename the installed copy first. Existing files are never overwritten.

[faders.h](faders.h) contains the routing and calibration logic. To run the hardware-independent tests on Windows, run `zig cc test.c -o test.exe` followed by `.\test.exe`.

**Test status** — Serato DJ Pro 5.0.0 on macOS accepted the five-fader preset. All five physical faders were captured on a Mixtrack Pro II and replayed through the routing code. The original left tempo correction was tested in Serato. The Windows setup and simultaneous routing have been tested in simulation. A full live Windows test is still needed.
