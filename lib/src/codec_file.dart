/// An inspected upload or download file, with format-independent metadata.
/// The path is local only; use [metadata] for cloud attachment fields.
class Codecfile {
  final String path;
  final String encoding;
  final int originalsizebytes;
  final String originalsha256;
  final int storedsizebytes;
  final String storedsha256;

  /// A unique work directory owned by this result, or null when the caller
  /// owns the unchanged input. Delete only this directory after use.
  final String? temporarydirectory;

  /// Local diagnostic; not part of the cloud manifest.
  final String? fallback;

  const Codecfile({
    required this.path,
    required this.encoding,
    required this.originalsizebytes,
    required this.originalsha256,
    required this.storedsizebytes,
    required this.storedsha256,
    this.temporarydirectory,
    this.fallback,
  });

  bool get compressed => encoding != 'identity';

  Map<String, dynamic> get metadata => {
    'encoding': encoding,
    'originalsizebytes': originalsizebytes,
    'originalsha256': originalsha256,
    'storedsizebytes': storedsizebytes,
    'storedsha256': storedsha256,
  };
}
