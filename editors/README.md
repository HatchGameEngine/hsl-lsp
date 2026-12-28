# Editor setup

## Notepad++

The normal build makes the plugin on Windows, in `build/Release/hsl-npp`. Copy that folder into Notepad++'s `plugins` folder. See
[its README](notepad++/README.md).

## Neovim (0.11 or newer)

```lua
vim.filetype.add({ extension = { hsl = "hsl" } })
vim.lsp.config("hsl", { cmd = { "hsl-lsp" }, filetypes = { "hsl" }, root_markers = { ".git", "Scripts" } })
vim.lsp.enable("hsl")
```

## Helix

In `languages.toml`:

```toml
[language-server.hsl-lsp]
command = "hsl-lsp"

[[language]]
name = "hsl"
scope = "source.hsl"
file-types = ["hsl"]
comment-token = "//"
language-servers = ["hsl-lsp"]
```

## Settings

They go in `initializationOptions`, or in an `hsl` section through `workspace/didChangeConfiguration`.

| Setting | Default | |
| --- | --- | --- |
| `diagnostics.enabled` | `true` | Show errors |
| `diagnostics.warnings` | `true` | Also show warnings in open scripts |
| `diagnostics.checkWorkspace` | `true` | Show errors in scripts that aren't open |
| `enginePath` | | The HatchGameEngine source folder to read the API from in place of the built-in one |

