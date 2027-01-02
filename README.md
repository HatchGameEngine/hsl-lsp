# hsl-lsp

A [language server](https://microsoft.github.io/language-server-protocol/) for the Hatch Scripting Language. It gives any editor that supports language servers:

- The HSL compiler's errors for every script in the project, and its warnings for the scripts you have open. Like the compiler, it only reports the first error in each script.
- Completion for your scripts and for the engine's API via documentation and snippets.
- Documentation when you hover and a function's arguments as you type them.
- Go to Definition, the outline, and searching for a symbol in the project.

The errors come from the HSL compiler in the [hsl](https://github.com/HatchGameEngine/hsl) submodule.

To set up your editor, see [editors/README.md](editors/README.md).

## Building

```
git submodule update --init
cmake -B build
cmake --build build --config Release
```

On Windows with Visual Studio, `cmake -B build` makes `build/hsl-lsp.slnx`, which you can open and build as usual. You get:

| | |
| --- | --- |
| `build/Release/hsl-lsp.exe` | The language server |
| `build/Release/hsl-npp` | The Notepad++ plugin, ready to install or share |
| `editors/vscode/*.vsix` | The VS Code extension, once you build the `vscode-extension` project (needs Node.js) |

## Keeping up with the engine

- **API:** the built-in copy comes from the documentation comments in the engine's source. After it changes, run `hsl-lsp --make-api path/to/HatchGameEngine data/HatchAPI.json` and build again.
- **Compiler:** after `hsl` changes, run `git submodule update --remote` and build again.
