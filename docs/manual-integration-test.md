# Manual CFAPI integration test

Use a disposable Windows 11 VM or development account and a trusted LAN. This test changes CFAPI registration state and may leave hydrated local copies behind after cleanup.

## Fixture

Create the following content in the FileNest Server storage root:

```text
FileNestData/
├── hello.txt        (known text, for example "hello from FileNest")
├── Photos/
│   └── cat.jpg      (a valid image)
└── large.bin        (at least 128 MiB with a recorded SHA-256 digest)
```

Start the server using its repository instructions. Confirm authenticated `/api/v1/server` and `/api/v1/items?parent_id=root` requests succeed and the server advertises `protocol_version: 1`, `read: true`, and `range_requests: true`.

## Clean setup

1. Build Release and run `ctest` as shown in the root README.
2. Select a new empty local NTFS path, for example `C:\Users\Alice\FileNest`.
3. Run `filenest.exe configure --server http://192.168.1.50:8080 --sync-root C:\Users\Alice\FileNest` and enter the operator token.
4. Start `filenest.exe run` and leave its console open.
5. Open the configured directory in File Explorer.

## Namespace and hydration checks

1. Verify `hello.txt`, `Photos\cat.jpg`, and `large.bin` appear with cloud/online-only placeholder state.
2. In file Properties, confirm the logical sizes match the server while **Size on disk** remains near zero before hydration. Do not rely only on Explorer icon caching.
3. Confirm server access logs show metadata listing but no `/content` request during population.
4. Double-click `hello.txt`. Confirm one or more ranged `/content` requests occur, the console logs `FETCH_DATA`, and the text matches the server.
5. Open `Photos\cat.jpg` and verify the decoded image matches the source.
6. Open or copy `large.bin`. Observe multiple bounded transfers if the requested range is large, then compare SHA-256 values:

   ```powershell
   Get-FileHash C:\Users\Alice\FileNest\large.bin -Algorithm SHA256
   ```

7. Close files, stop the client with Ctrl+C, start it again, and verify the populated tree remains usable.

## Failure and cancellation checks

1. With an unhydrated copy of a test file present, stop or firewall the FileNest server.
2. Open that placeholder. Verify Explorer reports a cloud/network failure, the console logs a safe error, and the placeholder is not replaced by a truncated ordinary file.
3. Restore the server and retry; verify hydration succeeds.
4. Start hydration of a fresh large file and cancel the Explorer copy/download operation. Verify `CANCEL_FETCH_DATA` is logged and the client remains running.
5. Temporarily configure a bad token, restart the client, and verify startup reports `authentication_failed` without printing the token.

## Read-only checks

1. Hydrate `hello.txt` and attempt to edit it. The read-only attribute should make common editors refuse or require a save-as operation.
2. If an application nevertheless changes local state, confirm no upload request is made and the client never reports a successful server sync.
3. Create an ordinary local file with the same name as a new remote item and restart. Confirm population reports a filesystem conflict without deleting or replacing the local file.

## Cleanup

1. Preserve any local file you intentionally changed.
2. Stop `filenest.exe run`.
3. Run `filenest.exe unregister`.
4. Confirm online-only placeholders are gone and any fully hydrated entries are ordinary local files.
5. Delete the remaining test directory only after reviewing it. Delete `%LOCALAPPDATA%\FileNest\config.ini` and the `FileNest.Windows/v0-bearer-token` Credential Manager entry if the development configuration should also be forgotten.
