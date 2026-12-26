import 'codec_file.dart';

/// Browser builds can import the package without loading native code.
/// Local-file provisioning itself is not implemented on Web.
class Willcodec {
  Willcodec._();
  static bool get supported => false;
  static Future<int> encode(String input, String output) async => 6;
  static Future<int> decode(String input, String output) async => 6;
  static Future<Codecfile> preparefile({
    required String input,
    required String stagingdirectory,
    required String kind,
    required int maxoriginalbytes,
    bool allowcompression = true,
    int minimumsavingsbytes = 1,
  }) async => throw UnsupportedError('Browser file provisioning unavailable.');
  static Future<Codecfile> restorefile({
    required String input,
    required String stagingdirectory,
    required Map<String, dynamic> metadata,
    required int maxoriginalbytes,
  }) async => throw UnsupportedError('Browser file provisioning unavailable.');
}
