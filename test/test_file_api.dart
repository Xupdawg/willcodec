// Run with: dart run test/test_file_api.dart
import 'dart:io';
import 'dart:typed_data';
import 'package:crypto/crypto.dart';
import 'package:willcodec/willcodec.dart';

void check(bool ok, String message) {
  if (!ok) throw StateError(message);
}

Future<String> hash(File f) async =>
    (await sha256.bind(f.openRead()).first).toString();

Future<void> writewav(File file, {bool padded = false}) async {
  const frames = 160000;
  final headerbytes = padded ? 4096 : 44;
  final buffer = ByteData(headerbytes);
  void tag(int offset, String value) {
    for (var i = 0; i < value.length; i++) {
      buffer.setUint8(offset + i, value.codeUnitAt(i));
    }
  }
  tag(0, 'RIFF');
  buffer.setUint32(4, headerbytes - 8 + frames * 2, Endian.little);
  tag(8, 'WAVEfmt ');
  buffer.setUint32(16, 16, Endian.little);
  buffer.setUint16(20, 1, Endian.little);
  buffer.setUint16(22, 1, Endian.little);
  buffer.setUint32(24, 16000, Endian.little);
  buffer.setUint32(28, 32000, Endian.little);
  buffer.setUint16(32, 2, Endian.little);
  buffer.setUint16(34, 16, Endian.little);
  if (padded) {
    tag(36, 'FLLR');
    buffer.setUint32(40, 4044, Endian.little);
    for (var i = 44; i < 4088; i++) {
      buffer.setUint8(i, i % 251);
    }
  }
  tag(headerbytes - 8, 'data');
  buffer.setUint32(headerbytes - 4, frames * 2, Endian.little);
  final out = await file.open(mode: FileMode.write);
  try {
    await out.writeFrom(buffer.buffer.asUint8List());
    final samples = ByteData(3200);
    for (var i = 0; i < 1600; i++) {
      samples.setInt16(i*2, (i % 200 - 100) * 120, Endian.little);
    }
    for (var i = 0; i < frames ~/ 1600; i++) {
      await out.writeFrom(samples.buffer.asUint8List());
    }
    await out.flush();
  } finally {
    await out.close();
  }
}

Future<void> main() async {
  if (!Willcodec.supported) throw UnsupportedError('Native platform required.');
  final work = await Directory.systemTemp.createTemp('willcodec-api-');
  const maxsize = 10 * 1024 * 1024;
  try {
    final source = File('${work.path}/sample.wav');
    await writewav(source);
    final originalhash = await hash(source);

    final prepared = await Willcodec.preparefile(
      input: source.path, stagingdirectory: work.path,
      kind: 'audio', maxoriginalbytes: maxsize,
    );
    check(prepared.encoding == 'flac', 'Expected FLAC.');
    check(prepared.originalsha256 == originalhash, 'Invalid original checksum.');
    check(prepared.storedsizebytes < prepared.originalsizebytes, 'Not smaller.');
    final restored = await Willcodec.restorefile(
      input: prepared.path, stagingdirectory: work.path,
      metadata: prepared.metadata, maxoriginalbytes: maxsize,
    );
    check(await hash(File(restored.path)) == originalhash, 'Restored bytes differ.');
    check(await hash(source) == originalhash, 'Original file changed.');

    // iOS recorder: 4096-byte WAV prefix, including nonzero filler.
    final iphone = File('${work.path}/iphone.wav');
    await writewav(iphone, padded: true);
    final iphonehash = await hash(iphone);
    final iphoneprepared = await Willcodec.preparefile(
      input: iphone.path, stagingdirectory: work.path,
      kind: 'audio', maxoriginalbytes: maxsize,
    );
    check(iphoneprepared.encoding == 'flac', 'iPhone WAV must compress.');
    final iphonerestored = await Willcodec.restorefile(
      input: iphoneprepared.path, stagingdirectory: work.path,
      metadata: iphoneprepared.metadata, maxoriginalbytes: maxsize,
    );
    check(await hash(File(iphonerestored.path)) == iphonehash,
        'iPhone WAV exact recovery failed.');
    check(await hash(iphone) == iphonehash, 'iPhone original changed.');

    for (final altered in [
      {...prepared.metadata, 'originalsizebytes': maxsize + 1},
      {...prepared.metadata, 'storedsha256': List.filled(64, '0').join()},
      {...prepared.metadata, 'originalsizebytes': prepared.originalsizebytes - 1},
      {...prepared.metadata, 'encoding': 'gzip'},
    ]) {
      bool rejected = false;
      try {
        await Willcodec.restorefile(
          input: prepared.path, stagingdirectory: work.path,
          metadata: altered, maxoriginalbytes: maxsize,
        );
      } catch (_) {
        rejected = true;
      }
      check(rejected, 'Unsafe attachment manifest was accepted.');
    }

    final image = File('${work.path}/sample.img');
    await image.writeAsBytes(List<int>.filled(100000, 65));
    final identity = await Willcodec.preparefile(
      input: image.path, stagingdirectory: work.path,
      kind: 'image', maxoriginalbytes: maxsize,
    );
    check(identity.encoding == 'identity' && identity.path == image.path,
        'Images must never be compressed.');
    check(identity.temporarydirectory == null, 'Identity must not own original.');
    check(identity.originalsha256 == identity.storedsha256, 'Identity hash differs.');
    final identityrestore = await Willcodec.restorefile(
      input: identity.path, stagingdirectory: work.path,
      metadata: identity.metadata, maxoriginalbytes: maxsize,
    );
    check(identityrestore.path == image.path, 'Identity restoration changed path.');

    final invalid = File('${work.path}/invalid.wav');
    await invalid.writeAsBytes([1,2,3,4,5,6]);
    final fallback = await Willcodec.preparefile(
      input: invalid.path, stagingdirectory: work.path,
      kind: 'audio', maxoriginalbytes: maxsize,
    );
    check(fallback.encoding == 'identity', 'Unsupported WAV must remain unchanged.');
    final disabled = await Willcodec.preparefile(
      input: source.path, stagingdirectory: work.path,
      kind: 'audio', maxoriginalbytes: maxsize, allowcompression: false,
    );
    check(disabled.encoding == 'identity', 'Opt-out not respected.');
    final threshold = await Willcodec.preparefile(
      input: source.path, stagingdirectory: work.path,
      kind: 'audio', maxoriginalbytes: maxsize,
      minimumsavingsbytes: await source.length(),
    );
    check(threshold.encoding == 'identity', 'Threshold not respected.');
    print('All package API tests passed.');
  } finally {
    await work.delete(recursive: true);
  }
}
