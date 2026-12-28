# HSL for Notepad++

A Notepad++ plugin for `.hsl`, the scripting language of [Hatch Game Engine](https://github.com/HatchGameEngine/HatchGameEngine). It shows
what the HSL language server, `hsl-lsp`, finds in your scripts. The server comes with it.

It needs 64-bit Notepad++ and was tested with version 8.9.9.1.

## Install

1. Close Notepad++.
2. Copy the `hsl-npp` folder into `C:\Program Files\Notepad++\plugins` so that you have `plugins\hsl-npp\hsl-npp.dll` and
   `plugins\hsl-npp\hsl-lsp.exe`. It needs both files.
3. Start Notepad++ and open a `.hsl` script.

## Use

| | |
|---|---|
| Errors and warnings | Underlined as you type. Hover over them for the message. |
| Plugins > HSL > Problems | Every script's errors and the open scripts' warnings. Double-click to go there. |
| Completion | As you type, or Ctrl+Alt+Space |
| Argument help | After `(` and `,`. Click the arrows for other versions of a function. |
| Documentation | Hover over a name |
| Go to definition / Go back | Ctrl+F12 / Ctrl+Shift+F12 |
| Go to symbol | Alt+F12. It lists the script's symbols, or searches the project once you type. |
| Snippets | Type `class`, `event`, `if`, `for`, `foreach`, `repeat`, `while`, `with`, `switch`, or `hitbox`, and choose the one marked `(snippet)`. Tab goes to the next place to fill in. |
| Brackets and quotes | Closed as you type. Typing one around a selection wraps it. |
| Indentation | Follows the brackets when you press Enter or close a block |

The Plugins > HSL menu can turn off errors, warnings, completion while typing, closing brackets, and indenting.

Change the shortcuts in Settings > Shortcut Mapper > Plugin commands. Change the colors in Settings > Style Configurator > HSL.

The project is the folder with the `.hproj` file. Without one, it's the outermost `Scripts` folder, or else the script's own folder.

A `.hsl` script opens as HSL even if the Style Configurator gives that extension to another language. If you pick another language for a
script from the Language menu, it stays.

Like the compiler, it reports the first error in each script. It can't find mistakes that only show up when the script runs, such as a
misspelled property.

The colors are chosen for a light or dark theme the first time the plugin runs. To choose again, close Notepad++ and delete `hsl-npp.xml` from
`%APPDATA%\Notepad++\plugins\config`.

## Updating it for a newer engine

The functions and constants it knows are built into the server. To use your own copy of the engine instead, choose Plugins > HSL > Update the engine
data and pick your `HatchGameEngine` folder. That also picks up functions you've added yourself. It reads the folder again each time Notepad++
starts, so it stays up to date. Use the built-in engine data goes back.

To change what's built in, see the README of the repo.

## Build

Build the repo as its README says. The plugin and the server are put in `build/Release/hsl-npp` which is the folder to install or share.

To debug, build Debug, copy `build/Debug/hsl-npp` to Notepad++'s `plugins` folder, start Notepad++, and use Debug > Attach to Process.
