# OrcaSlicer M1D

An unofficial build of [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) 2.5.4 for the **Sovol M1D** tool changer. Each toolhead can have its own nozzle size, and one print can use several of them: for example 0.4 mm for the walls, 0.8 mm for the infill and 0.2 mm for fine details.

> [!WARNING]
> **Beta – untested on real hardware.** No print has been made with this build yet. Check every plate in the G-code preview, watch the first layers and stay near the printer. Use at your own risk.
>
> Not affiliated with OrcaSlicer or Sovol.

## Download

**[Releases](https://github.com/schmint/OrcaSlicerM1D/releases)**: Windows only for now.

1. Download `OrcaSlicer_…_Windows_x64_portable.zip` (`arm64` for Windows on ARM).
2. Unzip it anywhere and start `orca-slicer.exe`.

The zip contains an empty `data_dir` folder. The build keeps its settings there and does not touch an installed OrcaSlicer. Keep the folder when you update.

## Features

- **A nozzle size per toolhead** (0.2 / 0.4 / 0.6 / 0.8 mm) for the seven tools of the M1D.
- **Different nozzles in one print.** The walls, the infill and other features can each be printed by another tool.
- **Filaments by head**, like in Sovol Slicer: the left nozzle (T1) and the right nozzle (T2–T7).
- **A process preset for each nozzle.** The nozzle's preset sets the line widths, speeds and layer height. Wall loops, infill density and the other settings come from the main process preset.
- **Layer heights that suit each nozzle.** Objects printed only with a large nozzle get thicker layers. Infill printed by a larger nozzle than the outer wall is combined over several layers.
- **Process presets for 0.6 and 0.8 mm nozzles**, picked automatically when everything is printed with the larger nozzle.
- **Nozzle suggestions after slicing:** a hint when a larger nozzle would save time, or when a smaller one would print fine details better. Nothing changes unless you click *Apply*. If no tool has that nozzle yet, you choose the toolhead for it.
- **M1D print modes** Normal, Copy and Mirror.
- **Print time estimates** that tell switching between the two carriages apart from fetching a tool from the dock.
- All new texts in every OrcaSlicer language (machine translated).

## Quick start

1. Select the **Sovol M1D** printer.
2. Set the nozzle of each toolhead: click the nozzle size next to its filament, for example *0.4 mm*.
3. Choose the tool for the walls, infill and other features under *Multimaterial → Filament for Features*, or slice and use the nozzle suggestions.
4. Below the process preset, each nozzle size has its own row. Check the preset next to each nozzle.
5. Slice, then check the G-code preview before printing.

## Feedback

Please report problems and the results of test prints in the [Issues](https://github.com/schmint/OrcaSlicerM1D/issues). Include the 3MF project, the G-code and a short description.

## Source code

The M1D code is on the branch [`release/m1d-2.5.4`](https://github.com/schmint/OrcaSlicerM1D/tree/release/m1d-2.5.4), based on OrcaSlicer v2.5.4. GitHub Actions builds every change on it, and test versions appear as draft releases. `main` follows the upstream OrcaSlicer repository apart from this README.

## Credits and license

Idea, testing and maintenance: [schmint](https://github.com/schmint). The code was written with Claude, an AI by Anthropic, which is one more reason to review it and test carefully.

Based on [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) and Sovol's M1D profiles. Licensed under the GNU Affero General Public License v3.0, like OrcaSlicer: see [LICENSE.txt](LICENSE.txt).

---

## Deutsch

Inoffizielle Version von OrcaSlicer 2.5.4 für den **Sovol M1D**. Jeder Druckkopf kann eine eigene Düsengröße haben, und ein Druck kann mehrere davon nutzen, zum Beispiel 0,4 mm für die Wände, 0,8 mm für die Füllung und 0,2 mm für feine Details. Nicht von OrcaSlicer oder Sovol.

**Beta – noch nicht auf echter Hardware getestet.** Jeden Druck in der G-Code-Vorschau prüfen, die ersten Schichten beobachten und in der Nähe des Druckers bleiben. Nutzung auf eigene Gefahr.

**Download:** unter [Releases](https://github.com/schmint/OrcaSlicerM1D/releases) die Datei `…_Windows_x64_portable.zip` herunterladen, entpacken und `orca-slicer.exe` starten. Die Einstellungen bleiben im Ordner `data_dir` und berühren ein installiertes OrcaSlicer nicht.

**Funktionen:** Düsengröße je Druckkopf und verschiedene Düsen in einem Druck; Filamente nach linker und rechter Düse getrennt; ein Prozessprofil je Düse; passende Schichthöhen je Düse; Düsen-Vorschläge nach dem Slicen (nur Hinweise, nichts ändert sich ohne *Anwenden*); M1D-Druckmodi Normal, Kopieren und Spiegeln; getrennte Zeiten für Schlitten- und Werkzeugwechsel.

**Rückmeldungen** bitte in den [Issues](https://github.com/schmint/OrcaSlicerM1D/issues), mit 3MF-Projekt, G-Code und kurzer Beschreibung.
