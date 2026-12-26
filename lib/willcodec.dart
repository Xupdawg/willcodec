/// File-based, reversible attachment compression for Will.
library;

export 'src/codec_file.dart';
export 'src/codec_stub.dart'
    if (dart.library.io) 'src/codec_native.dart';
