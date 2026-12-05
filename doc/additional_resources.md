# 3. Additional Resources

## 3.1. Examples

Example Routing Service XML configurations and `.proto` schemas are located under [`examples/shapes-protobuf`](../examples/shapes-protobuf):
- `shape_type.proto` — Proto3 schema for DDS Shapes Demo (`ShapeType`)
- `shapesdemo_protobuf_bridge.xml` — Complete Routing Service XML demonstrating `serialize` and `deserialize` routes

## 3.2. Using with RTI SAPIENT & Kafka Adapters

- **[rticonnextdds-gateway-sapient](https://github.com/daveseltz-collab/rticonnextdds-gateway-sapient)**: Pair `rtiprotobuftransf` (`wire_format=json` or `wire_format=binary`) with `rtisapientadapter` (`RTI::Sapient::Message`) to convert UK SAPIENT BSI Flex 335 v2.0 messages directly to and from structured DDS topics.
- **[RTI Routing Service Kafka Adapter](https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html)**: Pair `rtiprotobuftransf` (`buffer_member=payload.data`) with `rtikafkaadapter` (`RTI::Kafka::Message`) to publish and consume Protobuf-encoded Kafka topics.
