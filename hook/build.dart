import 'package:code_assets/code_assets.dart';
import 'package:hooks/hooks.dart';
import 'package:native_toolchain_c/native_toolchain_c.dart';

void main(List<String> args) async {
  await build(args, (input, output) async {
    if (!input.config.buildCodeAssets) return;
    final os = input.config.code.targetOS;
    // The complete streaming codec is for POSIX targets. Windows has a
    // deliberately unsupported implementation to keep builds linkable.
    if (os == OS.windows) {
      await CBuilder.library(
        name: 'willcodec',
        assetName: 'willcodec.dart',
        sources: ['src/unsupported.c'],
      ).run(input: input, output: output);
      return;
    }
    final builder = CBuilder.library(
      name: 'willcodec',
      assetName: 'willcodec.dart',
      sources: [
        'src/willflac.c',
        for (final source in [
          'bitmath', 'bitreader', 'bitwriter', 'cpu', 'crc', 'fixed',
          'float', 'format', 'lpc', 'md5', 'memory', 'metadata_iterators',
          'metadata_object', 'stream_decoder', 'stream_encoder',
          'stream_encoder_framing', 'window',
        ])
          'src/flac/src/libFLAC/$source.c',
      ],
      includes: [
        'src',
        'src/flac/include',
        'src/flac/src/libFLAC/include',
      ],
      defines: {
        '_POSIX_C_SOURCE': '200809L',
        '_FILE_OFFSET_BITS': '64',
        if (os == OS.linux || os == OS.android) '_DEFAULT_SOURCE': null,
        if (os == OS.iOS || os == OS.macOS) '_DARWIN_C_SOURCE': null,
        'FLAC__NO_ASM': '1',
        'FLAC__HAS_OGG': '0',
        'FLAC__NO_DLL': '1',
        'HAVE_FSEEKO': '1',
        'HAVE_STDINT_H': '1',
        'HAVE_INTTYPES_H': '1',
        'HAVE_LROUND': '1',
        'HAVE_SYS_PARAM_H': '1',
        'PACKAGE_VERSION': '"1.5.0"',
      },
      std: 'c11',
      flags: ['-fvisibility=hidden'],
      libraries: [if (os == OS.android || os == OS.linux) 'm'],
    );
    await builder.run(input: input, output: output);
  });
}
