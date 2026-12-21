> [!WARNING]
> **Beta – untested on real hardware.** This build has not been used for a single print yet. Check every plate in the G-code preview, watch the first layers and stay near the printer. Use at your own risk.
>
> Unofficial community build of OrcaSlicer 2.5.4 for the **Sovol M1D**. Not affiliated with OrcaSlicer or Sovol.

## New in beta 2

- **A process preset for each nozzle.** Below the process preset, every nozzle size in use has its own row with its preset right next to it. Line widths, speeds and layer height come from the nozzle's preset; wall loops, infill density and the other settings from the main preset.
- **Choose the toolhead for a new nozzle.** When you apply a nozzle suggestion and no tool has that nozzle yet, a dialog asks which toolhead gets it. A tool that already has the nozzle is used without asking.
- **Filaments by head**, like in Sovol Slicer: left nozzle (T1) and right nozzle (T2–T7). Click the nozzle size next to a filament to change it.
- Fixed: after applying the infill suggestion and deleting its modifiers, the prime tower was still printed.

## What it adds

- **A nozzle size per toolhead** (0.2 / 0.4 / 0.6 / 0.8 mm) for the seven tools of the M1D, and **different nozzles in one print** – for example walls with 0.4 mm and infill with 0.8 mm.
- **Layer heights that suit each nozzle.** Objects printed only with a large nozzle get thicker layers; infill printed by a larger nozzle than the outer wall is combined over several layers.
- **Process presets for 0.6 and 0.8 mm nozzles** appear as soon as such a nozzle is set. When everything is printed with a larger nozzle, the matching Sovol preset is selected automatically (only if the selected preset is an unchanged system preset; otherwise you get a hint).
- **Nozzle suggestions after slicing:** a hint when a larger nozzle would save time, or when a small nozzle would print fine details such as lettering better. Nothing changes unless you click *Apply*.
- **M1D print modes** Normal, Copy and Mirror in the sidebar.
- **Print time estimate** that tells switching between the two carriages apart from fetching a tool from the dock (the times are estimates).
- All new texts in every OrcaSlicer language (machine translated).

## Download

Windows only for now. Download **`…_Windows_x64_portable.zip`** (or `arm64` for Windows on ARM), unzip it anywhere and start `orca-slicer.exe`.

The zip contains an empty `data_dir` folder: this beta keeps its settings there and does **not** touch an installed OrcaSlicer. Keep the folder when you update.

## Feedback

Please report problems and results of test prints in the Issues of this repository – with the 3MF project, the G-code and a short description.

## Credits

Idea, testing and maintenance: schmint. The code was written with Claude, an AI by Anthropic – one more reason to review it and test carefully. Based on [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) (AGPL-3.0) and Sovol's M1D profiles.

---

## Deutsch (Kurzfassung)

**Beta – noch nicht auf echter Hardware getestet.** Jeden Druck in der G-Code-Vorschau prüfen, die ersten Schichten beobachten und in der Nähe des Druckers bleiben. Nutzung auf eigene Gefahr. Inoffizielle Version von OrcaSlicer 2.5.4 für den Sovol M1D, nicht von OrcaSlicer oder Sovol.

Neu in Beta 2: Prozessprofil je Düse (direkt neben der Düse), Abfrage des Toolheads für eine neue Düse, Filamente nach linker und rechter Düse getrennt, Prime Tower nach dem Löschen der Modifier behoben.

Insgesamt: Düsengröße je Toolhead und verschiedene Düsen in einem Druck, passende Schichthöhen je Düse, Prozessprofile für 0,6- und 0,8-mm-Düsen mit automatischer Auswahl, Düsen-Vorschläge nach dem Slicen (nur Hinweise), M1D-Druckmodi Normal/Kopie/Spiegelung, getrennte Zeiten für Schlitten- und Werkzeugwechsel.

Download: `…_Windows_x64_portable.zip` entpacken und `orca-slicer.exe` starten. Die Einstellungen bleiben im Ordner `data_dir` und berühren ein installiertes OrcaSlicer nicht.
