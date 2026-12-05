# 4. Release Notes

## 4.1. New Features (v1.0.0)

- Initial standalone release of `rtiprotobuftransf` (`RTI_TSFM_ProtobufTransformationPlugin_create`).
- Runtime `FileDescriptorSet` (`.pbdesc`) loading and dynamic Proto3 message reflection.
- Bidirectional conversion between DDS `DynamicData` (`struct`, `union`/`oneof`, `enum`, nested messages, sequences, maps) and Protocol Buffers v3.
- Support for both binary Protobuf (`wire_format=binary`) and canonical Proto3 JSON (`wire_format=json`) wire encodings.

## 4.2. Supported Platforms

- **Windows** x64 (Visual Studio 2019 / 2022) with RTI Connext DDS 7.3.0+ (tested on 7.7.0 LTS)
- **Linux** x64 / ARM64 (GCC 9+) with RTI Connext DDS 7.3.0+
- **macOS** x64 / Apple Silicon (Clang 12+) with RTI Connext DDS 7.3.0+
