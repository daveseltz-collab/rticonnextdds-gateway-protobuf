# RTI Routing Service Protobuf v3 Transformation Plugin

[![Connext DDS](https://img.shields.io/badge/RTI%20Connext%20DDS-7.3%2B-blue)](https://www.rti.com/products/connext-dds-professional)
[![Protobuf](https://img.shields.io/badge/Protocol%20Buffers-v3-orange)](https://protobuf.dev/)

**rticonnextdds-gateway-protobuf** provides `rtiprotobuftransf`, a standalone **RTI Routing Service Transformation Plugin** that converts dynamically typed DDS `DynamicData` samples to and from **Protocol Buffers (v3)** binary or canonical Proto3 JSON payloads using runtime `.pbdesc` (`FileDescriptorSet`) reflection.

It is designed to pair cleanly with byte-envelope transport adapters such as:
- **[rticonnextdds-gateway-sapient](https://github.com/daveseltz-collab/rticonnextdds-gateway-sapient)** (`RTI::Sapient::Message`) for UK SAPIENT BSI Flex 335 v2.0 sensor/fusion systems
- **[RTI Routing Service Kafka Adapter](https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html)** (`RTI::Kafka::Message`)
- **RTI Routing Service MQTT / Socket Adapters**

## Documentation

Full documentation (formatted in Sphinx reStructuredText matching the [RTI Routing Service Kafka Adapter](https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html) manual):

* [Welcome to RTI Routing Service Protobuf Transformation](doc/index.rst)
  * [1. Introduction](doc/introduction.rst)
  * [2. Configuration](doc/configuration.rst)
    * [2.1. Load the Protobuf Transformation Plugin](doc/configuration.rst#load-the-protobuf-transformation-plugin)
    * [2.2. Register Protobuf Envelope & User Data Types](doc/configuration.rst#register-protobuf-envelope--user-data-types)
    * [2.3. Configure QoS](doc/configuration.rst#configure-qos)
    * [2.4. Route Data from Protobuf to DDS](doc/configuration.rst#route-data-from-protobuf-to-dds)
    * [2.5. Route Data from DDS to Protobuf](doc/configuration.rst#route-data-from-dds-to-protobuf)
    * [2.6. Protobuf Transformation Configuration Properties](doc/configuration.rst#protobuf-transformation-configuration-properties)
  * [3. Additional Resources](doc/additional_resources.rst)
  * [4. Release Notes](doc/release_notes.rst)
  * [5. Copyrights](doc/copyright.rst)

### Building HTML Documentation Locally

```sh
pip install -r doc/requirements.txt
sphinx-build -b html doc build/doc/html
```
*(Or pass `-DRTIGATEWAY_ENABLE_DOCS=ON` when configuring CMake.)*

## Requirements

- **RTI Connext DDS Professional** 7.3.0 or newer (tested with 7.7.0 LTS)
- **CMake** 3.14+
- **Protocol Buffers (C++)** v3.x+ (e.g., via `vcpkg install protobuf:x64-windows` or system package)
- C++17 compiler (Visual Studio 2019/2022, GCC 9+, Clang 10+)

## Building

### Windows (PowerShell)

```powershell
cmake -S . -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\RTI\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DCONNEXTDDS_DIR=C:\RTI\rti_connext_dds-7.7.0
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Linux / macOS

```sh
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCONNEXTDDS_DIR=/path/to/rti_connext_dds-7.7.0
cmake --build build
ctest --test-dir build --output-on-failure
```

This produces:
- `rtiprotobuftransf.dll` (Windows Release) / `rtiprotobuftransfd.dll` (Windows Debug)
- `librtiprotobuftransf.so` (Linux) / `librtiprotobuftransf.dylib` (macOS)

## Quick Configuration Snippet

1. Generate a self-contained Protobuf descriptor set:
   ```sh
   protoc --descriptor_set_out=messages.pbdesc --include_imports my_messages.proto
   ```
2. Register `<transformation_plugin>` in Routing Service XML:
   ```xml
   <plugin_library name="GatewayPlugins">
       <transformation_plugin name="ProtobufTransformation">
           <dll>rtiprotobuftransf</dll>
           <create_function>RTI_TSFM_ProtobufTransformationPlugin_create</create_function>
       </transformation_plugin>
   </plugin_library>
   ```
3. Attach `<transformation>` to `<output>` or `<dds_output>`:
   ```xml
   <transformation plugin_name="GatewayPlugins::ProtobufTransformation">
       <input_type_name>ShapeType</input_type_name>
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
                   <value>shape_type.pbdesc</value>
               </element>
               <!-- Optional: 'binary' (default) or 'json' (Proto3 canonical JSON, e.g. for SAPIENT TCP) -->
               <element>
                   <name>wire_format</name>
                   <value>binary</value>
               </element>
           </value>
       </property>
   </transformation>
   ```
