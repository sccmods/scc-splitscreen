# SPLIT SCREEN

Two players on one PC in co-op, each with half the screen.

Game versions: retail 1.04 and Ubisoft Connect. On any other version it changes nothing (see its log).

## Install

In [SCC Mod Manager](https://github.com/sccmods/modmanager), press **+** and pick **SPLIT SCREEN**.

In the lobby, **Change Character** selects whose equipment you are editing.
Only that player's controls drive the lobby. On player 2's controller, **B** backs
out of an equipment row and **X** switches back to player 1.

## Notes

- [splitscreen](https://github.com/sccmods/notes/blob/main/splitscreen.md)

## Build

Clone [sccmods/modmanager](https://github.com/sccmods/modmanager), run `clone.bat` (puts this repo in
`mods\Splitscreen\`), then `build.bat Splitscreen`. Needs Visual Studio 2022+ with the x86 C++ tools.
