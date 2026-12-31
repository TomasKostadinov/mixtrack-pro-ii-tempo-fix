# Mixtrack Pro II Tempo Fix

[Download MixtrackTempoFix.exe](https://raw.githubusercontent.com/TomasKostadinov/mixtrack-pro-ii-tempo-fix/main/MixtrackTempoFix.exe) · Windows 11 x64 · Serato DJ Pro · Unsigned

On one Numark Mixtrack Pro II, Serato showed **−2.3%** with the left tempo fader at its physical zero mark on two computers. Both ends worked. The center sent MIDI values **78–79** instead of 64. This utility corrects that specific offset while you play. The right deck is unchanged.

**Test status** — The curve and preset worked with the controller in Serato DJ Pro 5.0.0 on macOS. Windows setup has only been simulated. Test on your Windows PC before a set.

## Run

1. Save any custom MIDI mapping, close Serato and connect the controller.
2. Run `MixtrackTempoFix.exe`. It uses [Windows MIDI Services](https://github.com/microsoft/MIDI) for shared input and the virtual port pair, installs the embedded preset and starts Serato. Leave the app running. It exits with Serato.
3. Pause the left deck, disable Sync and set the range to ±8%. Move the fader to the top, bottom and center. Check for **−8%, +8% and 0.0%** in Serato.

If the app cannot safely activate the mapping, open **Setup → MIDI** in Serato. Select the Mixtrack, check **Allow Serato Hardware Remapping**, enable **Tempo Links**, select **Mixtrack Mitte** and click **Load**. These names match the original preset and port.

**Undo** restores the MIDI preferences the app changed if they still match. It saves a backup under `HKCU\Software\MixtrackMitte\SeratoBackup`. For manual setup, reload your previous preset and restore your original remapping setting. The XML stays in `Music\_Serato_\MIDI\xml`.

## Build and adjust

Put [Zig 0.14.1](https://ziglang.org/download/#release-0.14.1) on your PATH. From the repository root run `.\build.cmd` on Windows or `sh build.cmd` on macOS or Linux. Both build the Windows EXE. The compiler embeds [the Serato preset](Mixtrack%20Mitte.xml) directly.

[tempo.h](tempo.h) reads channel 1, CC 13. It maps raw values 76–81 to 64 and scales each side separately. The app sends the result on CC 117 through **Tempo Send → Tempo Links**. The preset suppresses the original CC 13 and assigns CC 117 to the left deck.

For a different center, move the fader back to zero from both directions. Read the raw **Fader** values in the app, adjust `CENTER_LOW` and `CENTER_HIGH` in [tempo.h](tempo.h) to cover those readings, then rebuild. If you edit the XML, back up and rename the previously installed copy first. The app refuses to overwrite a different preset with the same name.

To check all 128 values and MIDI filtering on Windows, run `zig cc test.c -o test.exe` followed by `.\test.exe`.
