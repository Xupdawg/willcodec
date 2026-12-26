# willcodec 0.3.0

Audio-only compression for Will, with common integrity metadata for unchanged
images and audio. No cloud upload/delete or editor changes are included.

## Decisions

- FLAC level 5 for completed, canonical 16-bit PCM WAV (44-byte header,
  mono/stereo); unsupported layouts, failed encoding, insufficient savings,
  or an opt-out return the unchanged original.
- Images and other files always remain byte-for-byte unchanged.
  No GZIP, zlib, Lepton, JPEG XL or image compression code is shipped.
- FLAC processing uses 4096-frame blocks on a worker isolate. Preparation,
  verification, hashing, and restoration from one coordinating isolate are
  serialized. No full file is loaded into memory by the codec.
- SHA-256 and lengths of both the input and stored bytes are checked. The
  bounded decoder validates the declared original size and FLAC MD5/sample
  count, and the Dart API verifies recovered WAV bytes against SHA-256.
- Temporary files are created in private, unique staging directories.
  Original files are never modified. The caller is responsible for removing
  only the temporary directory it receives, and cleaning up abandoned ones.
- The caller must use a trusted original-size limit appropriate to each kind
  of file. If a compressed cloud object exceeds an upload limit, split it
  after compression; reassemble and verify before restoring.
- 0.3.0 intentionally no longer accepts test-only GZIP manifests. No such
  cloud attachments have been deployed in Will under the discussed design.
  Do not replace a deployed decoder if GZIP data actually exists.

## Dependency

Package files belong at the root of a Git repository named willcodec:

```yaml
willcodec:
  git:
    url: https://github.com/Xupdawg/willcodec.git
    ref: main
```

The native build hook follows the Flutter 3.47.8 package_ffi template.
Requires a fresh Dart/Flutter and mobile build test before implementation.

## Preparation

```dart
import 'package:willcodec/willcodec.dart';

final prepared = await Willcodec.preparefile(
  input: savedpath,
  stagingdirectory: privateworkdir,
  kind: 'audio', // or 'image' for unchanged images
  maxoriginalbytes: trustedlimit,
);
```

Upload `prepared.path`. Persist `prepared.metadata` with the stable
attachment ID, storage path(s), original MIME type and other document
metadata. Never put local paths or temporary directories in cloud JSON.

Manifest fields: `encoding` ('flac' or 'identity'), `originalsizebytes`,
`originalsha256`, `storedsizebytes`, `storedsha256`.

Restoration:

```dart
final restored = await Willcodec.restorefile(
  input: downloadedpath,
  stagingdirectory: privateworkdir,
  metadata: manifest,
  maxoriginalbytes: trustedlimit,
);
```

Only after this returns successfully may the caller install the verified
file into the local media store. A failed restore throws. A result with
`temporarydirectory == null` points to the caller-owned input and must
not be deleted by codec cleanup. Legacy `encode`/`decode` functions are
for the old diagnostic only; integrations should use bounded restoration.

## Verification

- `python3 test/test_native.py [wav files ...]`: builds vendored portable
  native libFLAC and tests exact bounded recovery, invalid WAV, truncated
  FLAC, wrong declared sizes and refusal to overwrite existing outputs.
  See test/results.txt for the actual Linux native run.
- `dart run test/test_file_api.dart`: tests the Dart package API, including
  identity image handling, wrong manifests, fallback and byte recovery.
  Not executed in the source preparation environment, which lacks Dart.
- Native code is prepared for Android/iOS/Linux/macOS; only Linux C sources
  have been run. Windows and Web native compression are unsupported.
  Do not treat Linux measurements as mobile application RAM or throughput.

## License

Vendored reference libFLAC 1.5.0 (Xiph.Org BSD-style license), pinned
to commit 1507800de4b70e21be71f38caa0d9079d0bc6e45. Notices are retained.
