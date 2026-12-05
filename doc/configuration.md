# 2. Configuration

All configuration for `rtiprotobuftransf` is specified in *RTI Routing Service*'s XML configuration file.

## 2.1. Load the Protobuf Transformation Plugin

Register the shared library using `<transformation_plugin>` inside `<plugin_library>`:

```xml
<?xml version="1.0"?>
<dds>
    <plugin_library name="MyPlugins">
        <transformation_plugin name="ProtobufTransformation">
            <dll>rtiprotobuftransf</dll>
            <create_function>RTI_TSFM_ProtobufTransformationPlugin_create</create_function>
        </transformation_plugin>
    </plugin_library>
</dds>
```

> **Warning:** Ensure the directory containing `rtiprotobuftransf.dll` (Windows), `librtiprotobuftransf.so` (Linux), or `librtiprotobuftransf.dylib` (macOS) — as well as the Protobuf shared libraries — is on `PATH` / `LD_LIBRARY_PATH` or passed via `-pluginSearchPath`.

## 2.2. Supported Data Types & Type Mapping

`rtiprotobuftransf` reads or writes a raw payload member (specified by `buffer_member`, e.g., `payload.data`) whose DDS type is one of:
- `sequence<octet>` / `sequence<uint8>`
- `sequence<char>` / `sequence<int8>`
- `string`

### DDS <-> Protobuf v3 Type Mapping

| Protobuf v3 Type | DDS Type |
| --- | --- |
| `double`, `float` | `double` (`float64`), `float` (`float32`) |
| `int32`, `sint32`, `sfixed32` | `int32` (`long`), `int16` (`short`), `int8`, `char` |
| `int64`, `sint64`, `sfixed64` | `int64` (`long long`) |
| `uint32`, `fixed32` | `uint32` (`unsigned long`), `uint16`, `uint8`, `octet` |
| `uint64`, `fixed64` | `uint64` (`unsigned long long`) |
| `bool` | `boolean` |
| `string` | `string` |
| `bytes` | `sequence<octet>`, `sequence<char>`, or `string` |
| `enum` | `enum` or `int32` |
| `message` | `struct` |
| `oneof <name>` | `union` member named `<name>` (or matching optional struct members) |
| `repeated T` | `sequence<T>` |
| `map<K, V>` | `sequence<MapPair>` where `struct MapPair { K key; V value; }` |

## 2.3. Configure QoS for Unbounded Byte Envelopes

Envelope types such as `RTI::Protobuf::Message`, `RTI::Sapient::Message`, and `RTI::Kafka::Message` use unbounded `sequence<octet>` buffers. Configure pool buffer thresholds in QoS:

```xml
<qos_library name="GatewayQosLib">
    <qos_profile name="DefaultProfile" is_default_qos="true">
        <datareader_qos>
            <reader_resource_limits>
                <dynamically_allocate_fragmented_samples>true</dynamically_allocate_fragmented_samples>
            </reader_resource_limits>
            <property>
                <value>
                    <element>
                        <name>dds.data_reader.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                        <value>1048576</value>
                    </element>
                </value>
            </property>
        </datareader_qos>
        <datawriter_qos>
            <property>
                <value>
                    <element>
                        <name>dds.data_writer.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                        <value>1048576</value>
                    </element>
                </value>
            </property>
        </datawriter_qos>
    </qos_profile>
</qos_library>
```

## 2.4. Serialize DDS Samples to Protobuf

```xml
<output connection="sapient">
    <registered_type_name>RTI::Sapient::Message</registered_type_name>
    <transformation plugin_name="MyPlugins::ProtobufTransformation">
        <input_type_name>sapient_msg::bsi_flex_335_v2_0::SapientMessage</input_type_name>
        <property>
            <value>
                <element>
                    <name>transform_type</name>
                    <value>serialize</value>
                </element>
                <element>
                    <name>buffer_member</name>
                    <value>payload.data</value>
                </element>
                <element>
                    <name>descriptor_file</name>
                    <value>sapient_message.pbdesc</value>
                </element>
                <element>
                    <name>wire_format</name>
                    <value>json</value>
                </element>
            </value>
        </property>
    </transformation>
</output>
```

## 2.5. Deserialize Protobuf Payloads to DDS

```xml
<dds_output participant="dds">
    <topic_name>SapientInTopic</topic_name>
    <registered_type_name>sapient_msg::bsi_flex_335_v2_0::SapientMessage</registered_type_name>
    <transformation plugin_name="MyPlugins::ProtobufTransformation">
        <input_type_name>RTI::Sapient::Message</input_type_name>
        <property>
            <value>
                <element>
                    <name>transform_type</name>
                    <value>deserialize</value>
                </element>
                <element>
                    <name>buffer_member</name>
                    <value>payload.data</value>
                </element>
                <element>
                    <name>descriptor_file</name>
                    <value>sapient_message.pbdesc</value>
                </element>
                <element>
                    <name>wire_format</name>
                    <value>json</value>
                </element>
            </value>
        </property>
    </transformation>
</dds_output>
```

## 2.6. Configuration Properties

| Property | Required | Default | Accepted Values | Description |
| --- | --- | --- | --- | --- |
| `transform_type` | Yes | — | `serialize`, `deserialize` | `serialize` converts DDS `DynamicData` -> Protobuf bytes in `buffer_member`; `deserialize` converts `buffer_member` -> DDS `DynamicData`. |
| `buffer_member` | Yes | — | Member path string | Dot-separated path to the byte/string buffer field on the envelope type (e.g. `payload.data`). |
| `descriptor_file` | Yes | — | File path | Path to a binary `FileDescriptorSet` generated with `protoc --descriptor_set_out=... --include_imports`. |
| `message_type` | No | Derived from DDS type | Fully qualified Protobuf message name | Target Protobuf message type (e.g. `sapient_msg.bsi_flex_335_v2_0.SapientMessage`). Derived by replacing `::` with `.` when omitted. |
| `wire_format` | No | `binary` | `binary`, `json` | `binary` uses standard Protobuf wire encoding; `json` uses canonical Proto3 JSON encoding. |
