# Architecture notes

```text
File Explorer
    │ FETCH_DATA / CANCEL_FETCH_DATA
Windows Cloud Files API (CFAPI)
    │ worker queue, 4 KiB-aligned TRANSFER_DATA
FileNest SyncProvider
    │ FileNestClient abstraction
WinHTTP
    │ authenticated protocol-v0 GET + Range
FileNest Server
```

## Components

- `src/model` owns remote metadata and strict protocol-v0 JSON mapping. Unknown JSON fields are ignored for forward compatibility; required fields and 64-bit sizes remain strict.
- `src/client` owns endpoint construction, bearer authentication, HTTP status mapping, streaming bounds, and the WinHTTP transport. Opaque IDs are never interpreted as paths.
- `src/config` owns the two-field configuration file and Windows Credential Manager token. The environment fallback exists only for development.
- `src/cfapi` owns Windows name policy, the versioned placeholder identity, range alignment, registration, population, callbacks, worker threads, cancellation, and transfers.
- `src/core` owns typed errors, UTF conversion, Windows error formatting, JSON, and thread-safe stderr logging.
- `src/app` is a thin command-line lifecycle.

## Placeholder identity

The identity is bounded to 2,056 bytes and uses network byte order:

```text
offset  size  value
0       4     ASCII "FNID"
4       1     version 1
5       1     reserved, must be zero
6       2     opaque ID byte length (big endian, 1..2048)
8       n     unchanged UTF-8 opaque FileNest item ID
```

The decoder requires an exact length, valid UTF-8, the known version, and no NUL. Tokens, URLs, revisions, and local paths are never included.

## Read-only and refresh model

Protocol v0 declares no write or changes endpoints. FileNest therefore registers a partial-hydration root but an always-full namespace: all known directory metadata is recursively present after startup and CFAPI never needs an invented `FETCH_PLACEHOLDERS` protocol call. Startup adds missing placeholders and validates conflicts. It deliberately does not infer deletions or modify hydrated data.

The in-sync policy tracks all file and directory metadata changes, and files begin with the read-only attribute. These signals prevent the UI from implying local edits have uploaded; no local watcher performs destructive remote actions.

## Hydration invariants

- Callback-owned pointers are copied before returning from the callback.
- Network work runs on two `std::jthread` workers.
- Requested offsets and lengths are checked as signed 64-bit values, clamped to the logical size, and expanded to 4 KiB boundaries except at EOF.
- HTTP content is requested only through the protocol-defined single-range response, which must return HTTP 206 and exactly the expected byte count.
- Transfers are at most 1 MiB and aligned; only the final EOF transfer may have a non-aligned length.
- Cancellation is keyed by CFAPI request key and propagated with `std::stop_source`.
- Partial, short, or failed downloads complete the remaining range with a `STATUS_CLOUD_FILE_*` failure.

## Packaging boundary

`CfRegisterSyncRoot` and `CfConnectSyncRoot` provide the functional desktop prototype. A production File Explorer integration needs package identity, a `windows.cloudFiles` extension, activation, and `Windows.Storage.Provider` metadata. That is intentionally a separate packaging phase rather than an undocumented registry implementation.
