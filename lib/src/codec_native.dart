import 'dart:async';
import 'dart:ffi';
import 'dart:io';
import 'dart:isolate';

import 'package:crypto/crypto.dart';
import 'package:ffi/ffi.dart';

import 'codec_file.dart';

@Native<Int32 Function(Pointer<Utf8>, Pointer<Utf8>)>(
  assetId: 'package:willcodec/willcodec.dart', symbol: 'willflac_encode',
)
external int _encode(Pointer<Utf8> input, Pointer<Utf8> output);
@Native<Int32 Function(Pointer<Utf8>, Pointer<Utf8>)>(
  assetId: 'package:willcodec/willcodec.dart', symbol: 'willflac_decode',
)
external int _decode(Pointer<Utf8> input, Pointer<Utf8> output);
@Native<Int32 Function(Pointer<Utf8>, Pointer<Utf8>, Uint64)>(
  assetId: 'package:willcodec/willcodec.dart', symbol: 'willflac_decode_bounded',
)
external int _decodebounded(Pointer<Utf8> input, Pointer<Utf8> output, int size);
class Willcodec {
  Willcodec._();

  static bool get supported =>
      Platform.isAndroid || Platform.isIOS || Platform.isLinux ||
      Platform.isMacOS;

  // Serialize work submitted from this isolate, including legacy test methods.
  // Use one coordinating isolate per application. Different app processes/
  // isolates are not mutually locked.
  static Future<void> _pending = Future<void>.value();

  static Future<T> _serial<T>(Future<T> Function() action) async {
    final previous = _pending;
    final release = Completer<void>();
    _pending = release.future;
    await previous;
    try {
      return await action();
    } finally {
      release.complete();
    }
  }

  /// Legacy FLAC test APIs (decode without a declared size).
  static Future<int> encode(String input, String output) =>
      _runNative('flac', input, output);
  static Future<int> decode(String input, String output) =>
      _runNative('flacdecode', input, output);

  static Future<int> _runNative(String op, String input, String output,
      [int size = 0]) async {
    try {
      return await _serial(() => Isolate.run(() => _native(op, input, output, size)));
    } catch (_) {
      return 7;
    }
  }

  /// Choose FLAC for audio; preserve images and other files unchanged.
  /// [input] must be a closed, immutable saved file, not a recording in progress.
  /// [maxoriginalbytes] is the application's trusted type-specific storage cap.
  /// Encoding, verification, hashing and temporary file IO run off the UI.
  static Future<Codecfile> preparefile({
    required String input,
    required String stagingdirectory,
    required String kind,
    required int maxoriginalbytes,
    bool allowcompression = true,
    int minimumsavingsbytes = 1,
  }) => _serial(() => Isolate.run(() => _prepare(
      input, stagingdirectory, kind, maxoriginalbytes,
      allowcompression, minimumsavingsbytes)));

  /// Verify the received stored file and produce a verified original file.
  /// Never installs into the live editor or overwrites any existing local file.
  /// The caller owns the downloaded input and the returned temporary directory.
  static Future<Codecfile> restorefile({
    required String input,
    required String stagingdirectory,
    required Map<String, dynamic> metadata,
    required int maxoriginalbytes,
  }) {
    // Copy only primitive, validated fields before passing to a worker.
    final manifest = _Manifest.parse(metadata, maxoriginalbytes);
    return _serial(() => Isolate.run(() => _restore(
        input, stagingdirectory, manifest, maxoriginalbytes)));
  }

  static int _native(String op, String input, String output, [int size = 0]) {
    if (!supported) return 6;
    if (input.contains('\u0000') || output.contains('\u0000') ||
        input.isEmpty || output.isEmpty) return 2;
    if (op == 'flacbounded' && size <= 0) return 5;
    try {
      final source = input.toNativeUtf8(allocator: calloc);
      try {
        final destination = output.toNativeUtf8(allocator: calloc);
        try {
          switch (op) {
            case 'flac': return _encode(source, destination);
            case 'flacdecode': return _decode(source, destination);
            case 'flacbounded': return _decodebounded(source, destination, size);
            default: return 6;
          }
        } finally {
          calloc.free(destination);
        }
      } finally {
        calloc.free(source);
      }
    } catch (_) {
      return 7;
    }
  }

  static Future<Codecfile> _prepare(String input, String stagingdirectory,
      String kind, int maxoriginalbytes, bool allowcompression,
      int minimumsavingsbytes) async {
    if (kind != 'audio' && kind != 'image' && kind != 'file') {
      throw ArgumentError.value(kind, 'kind', 'Use audio, image or file.');
    }
    if (minimumsavingsbytes < 1) {
      throw ArgumentError.value(minimumsavingsbytes, 'minimumsavingsbytes');
    }
    final original = await _inspect(input, maxoriginalbytes);
    const encoding = 'flac';

    Codecfile identity(String fallback) => Codecfile(
      path: input, encoding: 'identity',
      originalsizebytes: original.size, originalsha256: original.hash,
      storedsizebytes: original.size, storedsha256: original.hash,
      fallback: fallback,
    );

    if (kind != 'audio') return identity('originalpreserved');
    if (!allowcompression) return identity('compressiondisabled');
    if (original.size <= minimumsavingsbytes) return identity('nosavings');
    if (!supported) return identity('unsupportedplatform');

    Directory? temp;
    bool keep = false;
    try {
      temp = await _workspace(stagingdirectory);
      final encoded = '${temp.path}/encoded.flac';
      final status = _native(encoding, input, encoded);
      if (status != 0) {
        await _unchanged(input, original, maxoriginalbytes);
        return identity('codecstatus$status');
      }
      final file = File(encoded);
      if (original.size - (await file.length()) < minimumsavingsbytes) {
        await _unchanged(input, original, maxoriginalbytes);
        return identity('nosavings');
      }
      final stored = await _inspect(encoded, original.size);
      final verified = File('${temp.path}/verify.tmp');
      final decodestatus = _native(
          'flacbounded',
          encoded, verified.path, original.size);
      if (decodestatus != 0) {
        await _unchanged(input, original, maxoriginalbytes);
        return identity('verificationdecodefailed');
      }
      final decoded = await _inspect(verified.path, original.size);
      if (decoded.size != original.size || decoded.hash != original.hash) {
        await _unchanged(input, original, maxoriginalbytes);
        return identity('verificationmismatch');
      }
      await verified.delete();
      await _unchanged(input, original, maxoriginalbytes);
      final result = Codecfile(
        path: encoded, encoding: encoding,
        originalsizebytes: original.size, originalsha256: original.hash,
        storedsizebytes: stored.size, storedsha256: stored.hash,
        temporarydirectory: temp.path,
      );
      keep = true;
      return result;
    } catch (_) {
      // A failed conversion or temporary disk error must not lose the input.
      // A changed/missing input is NOT eligible for fallback: fail the sync.
      await _unchanged(input, original, maxoriginalbytes);
      return identity('compressionfailed');
    } finally {
      if (!keep && temp != null) await _cleanup(temp);
    }
  }

  static Future<Codecfile> _restore(String input, String stagingdirectory,
      _Manifest manifest, int maxoriginalbytes) async {
    final stored = await _inspect(input, maxoriginalbytes);
    if (stored.size != manifest.storedsize ||
        stored.hash != manifest.storedhash) {
      throw StateError('Stored attachment failed size or SHA-256 verification.');
    }

    Codecfile result(String path, [String? temporarydirectory]) => Codecfile(
      path: path, encoding: manifest.encoding,
      originalsizebytes: manifest.originalsize,
      originalsha256: manifest.originalhash,
      storedsizebytes: manifest.storedsize, storedsha256: manifest.storedhash,
      temporarydirectory: temporarydirectory,
    );

    if (manifest.encoding == 'identity') return result(input);
    if (!supported) throw UnsupportedError('Attachment codec unavailable.');

    final temp = await _workspace(stagingdirectory);
    bool keep = false;
    try {
      final decoded = '${temp.path}/restored.tmp';
      final status = _native(
          'flacbounded',
          input, decoded, manifest.originalsize);
      if (status != 0) throw StateError('Attachment decoding failed: $status');
      final original = await _inspect(decoded, manifest.originalsize);
      if (original.size != manifest.originalsize ||
          original.hash != manifest.originalhash) {
        throw StateError('Restored attachment failed size or SHA-256 verification.');
      }
      final restored = result(decoded, temp.path);
      keep = true;
      return restored;
    } finally {
      if (!keep) await _cleanup(temp);
    }
  }

  static Future<Directory> _workspace(String root) async {
    if (root.isEmpty || root.contains('\u0000')) {
      throw ArgumentError('Invalid staging directory.');
    }
    final directory = await Directory(root).create(recursive: true);
    return directory.createTemp('willcodec-');
  }

  static Future<void> _cleanup(Directory directory) async {
    // A crash or cleanup failure can leave a private staging directory; the
    // sync owner must clean abandoned workspaces before reusing its workspace.
    try {
      if (await directory.exists()) await directory.delete(recursive: true);
    } catch (_) {}
  }

  static Future<void> _unchanged(
      String input, _Fileinfo original, int limit) async {
    final now = await _inspect(input, limit);
    if (now.size != original.size || now.hash != original.hash) {
      throw StateError('Original attachment changed during preparation.');
    }
  }

  static Future<_Fileinfo> _inspect(String path, int limit) async {
    if (limit <= 0 || path.isEmpty || path.contains('\u0000')) {
      throw ArgumentError('Invalid file or size limit.');
    }
    final file = File(path);
    final before = await file.stat();
    if (before.type != FileSystemEntityType.file ||
        before.size <= 0 || before.size > limit) {
      throw StateError('Attachment is missing, empty or exceeds its size limit.');
    }
    int count = 0;
    Stream<List<int>> checked() async* {
      await for (final chunk in file.openRead()) {
        count += chunk.length;
        if (count > before.size) throw StateError('Attachment grew during hashing.');
        yield chunk;
      }
      if (count != before.size) throw StateError('Attachment length changed.');
    }
    final digest = await sha256.bind(checked()).first;
    final after = await file.stat();
    if (after.type != FileSystemEntityType.file || after.size != before.size ||
        after.modified != before.modified) {
      throw StateError('Attachment changed during hashing.');
    }
    return _Fileinfo(before.size, digest.toString());
  }
}

class _Fileinfo {
  final int size;
  final String hash;
  const _Fileinfo(this.size, this.hash);
}

class _Manifest {
  static const _encodings = {'identity', 'flac'};
  final String encoding;
  final int originalsize, storedsize;
  final String originalhash, storedhash;
  const _Manifest(this.encoding, this.originalsize, this.storedsize,
      this.originalhash, this.storedhash);

  factory _Manifest.parse(Map<String, dynamic> data, int limit) {
    final e = data['encoding'];
    final os = data['originalsizebytes'];
    final ss = data['storedsizebytes'];
    final oh = data['originalsha256'];
    final sh = data['storedsha256'];
    final pattern = RegExp(r'^[a-f0-9]{64}$');
    if (e is! String || !_encodings.contains(e) ||
        os is! int || ss is! int || os <= 0 || ss <= 0 ||
        os > limit || ss > os ||
        oh is! String || sh is! String ||
        !pattern.hasMatch(oh) || !pattern.hasMatch(sh)) {
      throw FormatException('Invalid attachment codec metadata.');
    }
    if ((e == 'identity' && (os != ss || oh != sh)) ||
        (e != 'identity' && ss >= os)) {
      throw const FormatException('Inconsistent attachment codec metadata.');
    }
    return _Manifest(e, os, ss, oh, sh);
  }
}
