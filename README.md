# Reqsend

A lightweight HTTP and WebSocket client for Linux, built with C++17 and Qt Quick.

## Quick start

```sh
make run
```

Building requires GNU Make, CMake 3.21+, a C++17 compiler, libcurl 8.16+ with WebSocket support, and Qt 6.8+ with Qt Base, Qt Quick, Quick Controls, Quick Dialogs, and Qt Test. On Omarchy, the Qt libraries come with the system. The release executable uses those shared libraries.

| Command | What it does |
| --- | --- |
| `make` or `make help` | List the available commands |
| `make configure` | Configure the CMake build |
| `make build` | Build Reqsend and its test executable |
| `make run` | Build and launch Reqsend |
| `make test` | Run the tests offscreen |
| `make install` | Install the app and launcher under `~/.local` |
| `make uninstall` | Remove the installed files using the build directory's install manifest |
| `make clean` | Remove the build directory |

Override the defaults with options such as `BUILD_TYPE=Debug`, `JOBS=4`, or `PREFIX=/path/to/install`. Run `make uninstall` before `make clean` if you want to remove an installation.

## Using Reqsend

- **Requests.** Send standard or custom HTTP methods with headers, query parameters, and JSON, text, form, multipart, or binary bodies. The URL and parameter table update each other. The response pane shows the status, headers, body preview, timing, and size.
- **WebSockets.** Enter a `ws://` or `wss://` URL and click **Connect**. Parameters and headers apply to the handshake. Send text or hexadecimal bytes from **Messages** and view incoming messages in the same pane. Each tab has its own connection.
- **Collections.** Use **+** beside **Collections** to create one. Right-click a collection to rename it. Right-click a collection or folder to add a folder or request. Drag saved requests between folders and collections. Click a request title to rename it, then press **Enter** to save or **Esc** to cancel.
- **Import and export.** Use Postman Collection JSON to exchange collections with their nested folders. Reqsend exports v2.1 JSON. WebSocket entries export their URL and handshake headers as GET requests. Postman variables, authorization helpers, and scripts require manual setup.
- **Tabs and panes.** Drag a tab or saved request onto the workspace to place it in a pane. Use **+** in the tab bar to open a blank request in a new pane. The window supports up to two or four panes depending on its size. **×** on a pane hides it while keeping its tab open.

| Shortcut | Action |
| --- | --- |
| Ctrl+Enter | Send |
| Ctrl+L | Focus the URL |
| Ctrl+S | Save the request |
| Ctrl+T or Ctrl+N | Open a request tab |
| Ctrl+W | Close the active tab |

Reqsend restores open tabs, drafts, and the pane layout on restart. It stores collections and workspace data in `$XDG_DATA_HOME/reqsend/`, which defaults to `~/.local/share/reqsend/`. Saved requests and exports can include credentials entered in headers or bodies. Attachments are referenced by local path.
