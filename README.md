# FileNest for Windows

FileNest is an open-source, self-hosted file storage platform. This repository contains its native Windows sync provider: a small C++ application that connects File Explorer to a FileNest server through Microsoft's supported Cloud Files API (CFAPI).

> **Development status: read-only prototype.** This client downloads server content on demand, but it never uploads, deletes, renames, or resolves conflicts on the server. A local edit is not synchronized. Do not use the sync root as the only copy of changed data.

The initial version proves the core path: remote metadata becomes an online-only placeholder, and opening that placeholder issues a byte-range request to FileNest and hydrates it with `CfExecute`. It is not a filesystem driver, virtual disk, OneDrive impersonator, or continuous synchronization engine.

## Screenshot

Screenshot intentionally not yet available. A real File Explorer capture will be added after the first packaged integration run; this project does not use a fabricated mock screenshot.

## Requirements

- Windows 11 x64 on an NTFS volume. CFAPI exists on older supported Windows releases, but Windows 11 is this prototype's manual integration target.
- Visual Studio 2022 17.8 or newer with **Desktop development with C++**.
- MSVC C++ build tools, CMake tools for Windows, and a Windows 11 SDK (`10.0.22621.0` or newer; `10.0.26100.0` recommended).
- A running FileNest server implementing protocol v0 (`protocol_version: 1`, `/api/v1`) with `read` and `range_requests` capabilities.
- A bearer token configured by the FileNest server operator.

The client has no third-party runtime or networking dependencies. It links to `CldApi`, `WinHTTP`, Credential Manager, and other Windows SDK libraries.

## Build and test

From an **x64 Native Tools Command Prompt for VS 2022** at this repository root:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The executable is `build\Release\filenest.exe`. To build in Visual Studio instead, open the repository as a CMake project or open `build\FileNestWindows.sln` after the configure command.

Non-Windows contributors can compile and run `filenest_core` and `filenest_tests`; the executable and CFAPI sources are intentionally built only when `WIN32` is true.

## Server setup

Start FileNest Server according to the server repository's instructions, set its v0 operator token, and put test files in its configured storage root. The Windows client uses only these protocol-defined requests:

```text
GET /api/v1/server
GET /api/v1/items?parent_id=<opaque-id>
GET /api/v1/items/<opaque-id>
GET /api/v1/items/<opaque-id>/content
```

Every request except health sends `Authorization: Bearer <token>`. Item IDs are percent-encoded and treated as opaque. No write, change-feed, discovery, or invented endpoint is used.

Before involving CFAPI, verify the server and credential from a trusted machine:

```powershell
$headers = @{ Authorization = "Bearer $env:FILENEST_TOKEN" }
Invoke-RestMethod -Uri "http://192.168.1.50:8080/api/v1/server" -Headers $headers
Invoke-RestMethod -Uri "http://192.168.1.50:8080/api/v1/items?parent_id=root" -Headers $headers
```

### Development HTTP warning

Plain HTTP exposes bearer tokens, metadata, and file bytes to anyone who can observe the network. Use it only on an isolated, trusted development LAN. Internet or untrusted-network use requires a correctly configured HTTPS reverse proxy. The client uses normal Windows TLS validation and never disables certificate checks.

## Configure and run

Choose a new or empty directory on a local NTFS volume. Do not place it inside OneDrive or another registered sync root.

```powershell
.\build\Release\filenest.exe configure `
  --server http://192.168.1.50:8080 `
  --sync-root "$env:USERPROFILE\FileNest"

.\build\Release\filenest.exe run
```

`configure` prompts for the token with console echo disabled. The server URL and sync-root path are written to `%LOCALAPPDATA%\FileNest\config.ini`; the token is stored as the generic credential `FileNest.Windows/v0-bearer-token` in Windows Credential Manager. Secrets are not stored in the configuration file, executable, placeholder identity, or logs.

If Credential Manager has no stored token, `run` accepts `FILENEST_TOKEN` as a clearly development-only fallback:

```powershell
$env:FILENEST_TOKEN = "development-token"
.\build\Release\filenest.exe run
```

Keep the console process running. CFAPI calls it when an application opens an unhydrated placeholder. Press Ctrl+C for a graceful disconnect. Restarting `run` performs another metadata population pass and adds missing placeholders; v0 does not yet reconcile removed, renamed, or changed existing placeholders because the server has no change journal.

## What happens at runtime

1. The client reads its non-secret configuration and obtains the token from Credential Manager.
2. WinHTTP calls `/api/v1/server`, requires protocol version 1, read support, and range-request support.
3. `CfRegisterSyncRoot` registers a FileNest-owned root with partial hydration and an always-full local namespace policy.
4. `CfConnectSyncRoot` registers fetch and cancellation callbacks.
5. The client recursively lists remote folders and creates metadata-only entries with `CfCreatePlaceholders`.
6. File identities contain a versioned binary `FNID` record with only the opaque UTF-8 server ID.
7. A fetch callback is copied into a worker queue so network I/O does not block the CFAPI callback thread.
8. The requested range is aligned to CFAPI's 4 KiB transfer rule, downloaded with an HTTP `Range` header, and supplied in bounded chunks through `CfExecute`.
9. Cancellation, authentication, network, malformed-response, and short-read failures are returned as appropriate `STATUS_CLOUD_FILE_*` completion states.

Files are created read-only to discourage unsupported local edits. Windows also tracks local changes through the root's in-sync policy. The client does not claim such changes have synchronized.

More detail is in [the architecture notes](docs/architecture.md).

## Explorer and package identity

The prototype uses the documented desktop CFAPI registration path and works as an unpackaged console application. Browse directly to the configured sync root in File Explorer (pin it to Quick Access if useful). Placeholders and their hydration state are native Explorer objects.

Rich branded Navigation Pane placement, automatic activation when Explorer touches an offline file, custom status UI, thumbnails, and context menus require an MSIX package identity plus a `windows.cloudFiles` extension and `Windows.Storage.Provider` registration. Those production-shell features are deliberately not faked with registry hacks in this commit. Until packaging is added, the console must already be running to hydrate files.

## Manual integration test

The complete checklist is in [docs/manual-integration-test.md](docs/manual-integration-test.md). Its fixture is:

```text
FileNestData/
├── hello.txt
├── Photos/
│   └── cat.jpg
└── large.bin
```

The test verifies that placeholders appear without eager file downloads, `hello.txt` and a large file hydrate correctly, and disconnecting the server produces a clean failure without corrupting the placeholder.

## Unsupported names and conflicts

The server can represent names that Windows cannot. Population stops with a clear error for control characters, `<>:"/\|?*`, trailing dots/spaces, names longer than 255 UTF-16 units, and reserved devices such as `CON` or `COM1.txt`. It also detects case-insensitive sibling collisions. Names are never silently changed.

An ordinary local file or directory at a remote item's path is a filesystem conflict and is left untouched. An existing file placeholder must decode to the same opaque remote ID.

## Troubleshooting

- **`CfRegisterSyncRoot` reports access denied:** use a directory owned by the current user on local NTFS. Do not run in a protected directory, network share, or another provider's sync root.
- **Cloud operation is invalid (`0x8007017C`):** confirm the volume supports CFAPI, the root is registered, and no other provider owns an ancestor or descendant directory. Run `unregister`, choose a new empty root, and retry.
- **Provider is not running / file will not open:** the unpackaged prototype must remain running in a console. Start `filenest run` before opening an online-only file.
- **Authentication failure:** rerun `configure` to replace the Credential Manager entry and confirm `/api/v1/server` returns HTTP 200 with that token.
- **Network unavailable:** check the server URL, firewall, and server process. HTTP status and safe CFAPI details are logged to stderr; authorization headers and content are not.
- **Unsupported filename or filesystem conflict:** rename the server-side item or clear the conflicting local entry after preserving any local data.
- **Placeholder metadata appears stale:** protocol v0 has no change feed. Unregister and recreate the development root for a clean snapshot.

## Remove a development sync root

Stop every running FileNest client, then run:

```powershell
.\build\Release\filenest.exe unregister
```

This calls `CfUnregisterSyncRoot`; per CFAPI behavior, unhydrated placeholders are removed and fully hydrated placeholders become ordinary local files. Review or back up locally changed/hydrated files before unregistering. The command leaves `%LOCALAPPDATA%\FileNest\config.ini` and the Credential Manager entry in place so the root can be registered again. Delete those manually only when you intend to forget the development configuration.

## Tests

The dependency-free test executable covers:

- JSON and protocol mapping, unknown fields, Unicode escapes, and invalid metadata;
- URL construction and percent-encoding of opaque IDs;
- versioned placeholder identity encoding and strict decoding;
- hydration range alignment and EOF handling;
- Windows filename validation;
- configuration round trips without credentials;
- client HTTP error mapping, authentication failures, and exact range streaming.

Explorer/CFAPI behavior still requires the manual Windows integration test; the unit suite does not pretend to emulate the Cloud Files filter.

## Known limitations and roadmap

- Read-only server behavior; no uploads, deletes, renames, sharing, or conflict resolution.
- No server change feed, removal reconciliation, revision update, or background journal.
- Initial population is recursive and eager for metadata only; file contents remain online-only.
- Two in-process hydration workers with cooperative cancellation; a blocked WinHTTP call can take up to its 30-second timeout to observe cancellation.
- Stderr logging only; rotating logs and ETW are future work.
- One configured server/root and one Credential Manager token per Windows user.
- No MSIX identity, branded shell extension, automatic startup, installer, updater, or GUI.

The next implementation phase should add a signed MSIX package and `windows.cloudFiles` activation, a server change cursor, revision-aware placeholder updates, durable per-account configuration, stronger cancellation of in-flight WinHTTP handles, and only then writable synchronization with explicit conflict semantics.

## Microsoft API references

- [Build a cloud file sync engine](https://learn.microsoft.com/windows/win32/cfapi/build-a-cloud-file-sync-engine)
- [`CfRegisterSyncRoot`](https://learn.microsoft.com/windows/win32/api/cfapi/nf-cfapi-cfregistersyncroot) and [`CfConnectSyncRoot`](https://learn.microsoft.com/windows/win32/api/cfapi/nf-cfapi-cfconnectsyncroot)
- [`CfCreatePlaceholders`](https://learn.microsoft.com/windows/win32/api/cfapi/nf-cfapi-cfcreateplaceholders)
- [`CfExecute`](https://learn.microsoft.com/windows/win32/api/cfapi/nf-cfapi-cfexecute) and [`CF_CALLBACK_PARAMETERS`](https://learn.microsoft.com/windows/win32/api/cfapi/ns-cfapi-cf_callback_parameters)

## License

FileNest for Windows is licensed under the [GNU General Public License v3](LICENSE).
