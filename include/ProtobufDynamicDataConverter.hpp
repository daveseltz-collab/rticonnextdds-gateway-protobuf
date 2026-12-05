#pragma once

#include <dds/core/xtypes/DynamicData.hpp>
#include <dds/core/xtypes/DynamicType.hpp>

#include <google/protobuf/descriptor.h>
#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/dynamic_message.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rti::gateway::protobuf {

enum class WireFormat {
    Binary,
    Json
};

class ProtobufDynamicDataConverter {
public:
    ProtobufDynamicDataConverter(
            const std::string& descriptor_file,
            const std::string& message_type,
            WireFormat wire_format = WireFormat::Binary);

    static ProtobufDynamicDataConverter from_descriptor_set(
            const google::protobuf::FileDescriptorSet& descriptor_set,
            const std::string& message_type,
            WireFormat wire_format = WireFormat::Binary);

    const std::string& message_type() const noexcept { return message_type_; }
    WireFormat wire_format() const noexcept { return wire_format_; }

    std::vector<std::uint8_t> serialize(const dds::core::xtypes::DynamicData& dds_sample) const;
    void deserialize(
            const std::uint8_t* bytes,
            std::size_t size,
            dds::core::xtypes::DynamicData& dds_sample) const;

    static std::vector<std::uint8_t> read_buffer_member(
            const dds::core::xtypes::DynamicData& container,
            const std::string& buffer_member);
    static void write_buffer_member(
            dds::core::xtypes::DynamicData& container,
            const std::string& buffer_member,
            const std::vector<std::uint8_t>& bytes);

    static std::string derive_protobuf_type_name(const std::string& dds_type_name);

private:
    ProtobufDynamicDataConverter() = default;
    void initialize_from_set(
            const google::protobuf::FileDescriptorSet& descriptor_set,
            const std::string& message_type,
            WireFormat wire_format);

    std::shared_ptr<google::protobuf::DescriptorPool> pool_;
    std::shared_ptr<google::protobuf::DynamicMessageFactory> factory_;
    const google::protobuf::Descriptor* descriptor_ = nullptr;
    std::string message_type_;
    WireFormat wire_format_ = WireFormat::Binary;
};

} // namespace rti::gateway::protobuf
