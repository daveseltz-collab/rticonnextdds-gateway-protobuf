#include "ProtobufDynamicDataConverter.hpp"

#include <dds/core/xtypes/CollectionTypes.hpp>
#include <dds/core/xtypes/MemberType.hpp>
#include <dds/core/xtypes/PrimitiveTypes.hpp>
#include <dds/core/xtypes/StructType.hpp>
#include <dds/core/xtypes/UnionType.hpp>

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

using namespace dds::core::xtypes;
using rti::gateway::protobuf::ProtobufDynamicDataConverter;
using rti::gateway::protobuf::WireFormat;

google::protobuf::FileDescriptorSet build_test_descriptors()
{
    google::protobuf::FileDescriptorSet set;
    auto* file = set.add_file();
    file->set_name("test_messages.proto");
    file->set_package("demo.v3");
    file->set_syntax("proto3");

    // message SubLocation { double lat = 1; double lon = 2; }
    auto* sub = file->add_message_type();
    sub->set_name("SubLocation");
    {
        auto* f1 = sub->add_field();
        f1->set_name("lat");
        f1->set_number(1);
        f1->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
        f1->set_type(google::protobuf::FieldDescriptorProto::TYPE_DOUBLE);

        auto* f2 = sub->add_field();
        f2->set_name("lon");
        f2->set_number(2);
        f2->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
        f2->set_type(google::protobuf::FieldDescriptorProto::TYPE_DOUBLE);
    }

    // message Telemetry { string node_id = 1; int32 seq = 2; SubLocation loc = 3;
    //                     repeated int32 readings = 4; oneof payload_choice { string alert_text = 5; int32 status_code = 6; } }
    auto* msg = file->add_message_type();
    msg->set_name("Telemetry");
    msg->add_oneof_decl()->set_name("payload_choice");

    auto add_field = [&](const char* name, int num,
                         google::protobuf::FieldDescriptorProto::Label label,
                         google::protobuf::FieldDescriptorProto::Type type,
                         const char* type_name = nullptr,
                         int oneof_idx = -1) {
        auto* f = msg->add_field();
        f->set_name(name);
        f->set_number(num);
        f->set_label(label);
        f->set_type(type);
        if (type_name != nullptr) f->set_type_name(type_name);
        if (oneof_idx >= 0) f->set_oneof_index(oneof_idx);
    };

    add_field("node_id", 1, google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL,
              google::protobuf::FieldDescriptorProto::TYPE_STRING);
    add_field("seq", 2, google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL,
              google::protobuf::FieldDescriptorProto::TYPE_INT32);
    add_field("loc", 3, google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL,
              google::protobuf::FieldDescriptorProto::TYPE_MESSAGE, ".demo.v3.SubLocation");
    add_field("readings", 4, google::protobuf::FieldDescriptorProto::LABEL_REPEATED,
              google::protobuf::FieldDescriptorProto::TYPE_INT32);
    add_field("alert_text", 5, google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL,
              google::protobuf::FieldDescriptorProto::TYPE_STRING, nullptr, 0);
    add_field("status_code", 6, google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL,
              google::protobuf::FieldDescriptorProto::TYPE_INT32, nullptr, 0);

    return set;
}

StructType make_dds_telemetry_type()
{
    StructType sub("SubLocation");
    sub.add_member(Member("lat", primitive_type<double>()));
    sub.add_member(Member("lon", primitive_type<double>()));

    UnionType choice("PayloadChoice", primitive_type<int32_t>());
    choice.add_member(UnionMember("alert_text", StringType(256), 1));
    choice.add_member(UnionMember("status_code", primitive_type<int32_t>(), 2));

    StructType telemetry("demo::v3::Telemetry");
    telemetry.add_member(Member("node_id", StringType(128)));
    telemetry.add_member(Member("seq", primitive_type<int32_t>()));
    telemetry.add_member(Member("loc", sub));
    telemetry.add_member(Member("readings", SequenceType(primitive_type<int32_t>(), 32)));
    telemetry.add_member(Member("payload_choice", choice).optional(true));
    return telemetry;
}

StructType make_envelope_type()
{
    StructType payload("MessagePayload");
    payload.add_member(Member("data", SequenceType(primitive_type<uint8_t>())));
    StructType env("Envelope");
    env.add_member(Member("payload", payload));
    return env;
}

void verify_roundtrip(WireFormat format)
{
    const auto descriptors = build_test_descriptors();
    const auto dds_type = make_dds_telemetry_type();
    const auto env_type = make_envelope_type();
    const auto pb_name = ProtobufDynamicDataConverter::derive_protobuf_type_name(dds_type.name());
    assert(pb_name == "demo.v3.Telemetry");

    auto converter = ProtobufDynamicDataConverter::from_descriptor_set(
            descriptors, pb_name, format);

    DynamicData input(dds_type);
    input.value<std::string>("node_id", "sensor-alpha");
    input.value<int32_t>("seq", 77);
    {
        auto loc = input.loan_value("loc");
        loc.get().value<double>("lat", 37.402);
        loc.get().value<double>("lon", -122.025);
    }
    input.set_values<int32_t>("readings", {10, 20, 30});
    {
        UnionType choice_type = static_cast<const UnionType&>(dds_type.member("payload_choice").type());
        DynamicData choice(choice_type);
        choice.value<std::string>("alert_text", "track-inbound");
        input.value<DynamicData>("payload_choice", choice);
    }

    const auto encoded = converter.serialize(input);
    assert(!encoded.empty());

    DynamicData envelope(env_type);
    ProtobufDynamicDataConverter::write_buffer_member(envelope, "payload.data", encoded);
    const auto extracted = ProtobufDynamicDataConverter::read_buffer_member(envelope, "payload.data");
    assert(extracted == encoded);

    DynamicData output(dds_type);
    converter.deserialize(extracted.data(), extracted.size(), output);

    assert(output.value<std::string>("node_id") == "sensor-alpha");
    assert(output.value<int32_t>("seq") == 77);
    DynamicData out_loc = output.value<DynamicData>("loc");
    assert(std::abs(out_loc.value<double>("lat") - 37.402) < 1e-6);
    assert(std::abs(out_loc.value<double>("lon") - (-122.025)) < 1e-6);
    const auto out_readings = output.get_values<int32_t>("readings");
    assert((out_readings == std::vector<int32_t>{10, 20, 30}));
    DynamicData out_choice = output.value<DynamicData>("payload_choice");
    assert(out_choice.get_discriminator() == 1);
    assert(out_choice.value<std::string>("alert_text") == "track-inbound");
}

} // namespace

int main()
{
    verify_roundtrip(WireFormat::Binary);
    verify_roundtrip(WireFormat::Json);
    std::cout << "ProtobufDynamicDataConverter binary & JSON round-trip tests passed.\n";
    return 0;
}
