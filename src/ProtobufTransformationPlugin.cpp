#include "ProtobufTransformationPlugin.hpp"
#include "ProtobufDynamicDataConverter.hpp"

#include <dds/core/xtypes/DynamicData.hpp>
#include <dds/sub/SampleInfo.hpp>
#include <rti/routing/transf/Transformation.hpp>

#include <algorithm>
#include <cctype>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using dds::core::xtypes::DynamicData;
using dds::core::xtypes::DynamicType;
using dds::sub::SampleInfo;
using rti::gateway::protobuf::ProtobufDynamicDataConverter;
using rti::gateway::protobuf::WireFormat;

std::string to_lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string get_required_property(
        const rti::routing::PropertySet& properties,
        const char* name)
{
    const auto it = properties.find(name);
    if (it == properties.end() || it->second.empty()) {
        throw std::invalid_argument(
                std::string("Missing required transformation property: ") + name);
    }
    return it->second;
}

std::string get_optional_property(
        const rti::routing::PropertySet& properties,
        const char* name,
        const std::string& fallback = {})
{
    const auto it = properties.find(name);
    return it == properties.end() ? fallback : it->second;
}

enum class TransformDirection {
    Serialize,
    Deserialize
};

class ProtobufTransformation : public rti::routing::transf::DynamicDataTransformation {
public:
    ProtobufTransformation(
            const rti::routing::TypeInfo& input_type_info,
            const rti::routing::TypeInfo& output_type_info,
            const rti::routing::PropertySet& properties)
        : output_type_(output_type_info.dynamic_type()),
          buffer_member_(get_required_property(properties, "buffer_member"))
    {
        const auto mode_str = to_lower(get_required_property(properties, "transform_type"));
        if (mode_str == "serialize") {
            direction_ = TransformDirection::Serialize;
        } else if (mode_str == "deserialize") {
            direction_ = TransformDirection::Deserialize;
        } else {
            throw std::invalid_argument(
                    "Invalid transform_type '" + mode_str +
                    "' (expected 'serialize' or 'deserialize')");
        }

        const auto format_str = to_lower(get_optional_property(properties, "wire_format", "binary"));
        WireFormat format = WireFormat::Binary;
        if (format_str == "binary" || format_str == "protobuf") {
            format = WireFormat::Binary;
        } else if (format_str == "json") {
            format = WireFormat::Json;
        } else {
            throw std::invalid_argument(
                    "Invalid wire_format '" + format_str + "' (expected 'binary' or 'json')");
        }

        const auto descriptor_file = get_required_property(properties, "descriptor_file");
        const std::string dds_type_name = direction_ == TransformDirection::Serialize
                ? input_type_info.type_name()
                : output_type_info.type_name();
        auto message_type = get_optional_property(properties, "message_type");
        if (message_type.empty()) {
            message_type = ProtobufDynamicDataConverter::derive_protobuf_type_name(dds_type_name);
        }

        converter_ = std::make_unique<ProtobufDynamicDataConverter>(
                descriptor_file,
                message_type,
                format);
    }

    void transform(
            std::vector<DynamicData*>& output_sample_seq,
            std::vector<SampleInfo*>& output_info_seq,
            const std::vector<DynamicData*>& input_sample_seq,
            const std::vector<SampleInfo*>& input_info_seq) override
    {
        output_sample_seq.reserve(input_sample_seq.size());
        output_info_seq.reserve(input_info_seq.size());

        for (std::size_t i = 0; i < input_sample_seq.size(); ++i) {
            const auto* in_sample = input_sample_seq[i];
            const auto* in_info = i < input_info_seq.size() ? input_info_seq[i] : nullptr;

            auto out_sample = std::make_unique<DynamicData>(output_type_);
            auto out_info = in_info != nullptr
                    ? std::make_unique<SampleInfo>(*in_info)
                    : std::make_unique<SampleInfo>();

            const bool valid = in_info == nullptr || in_info->valid();
            if (valid && in_sample != nullptr) {
                if (direction_ == TransformDirection::Serialize) {
                    const auto encoded = converter_->serialize(*in_sample);
                    ProtobufDynamicDataConverter::write_buffer_member(
                            *out_sample,
                            buffer_member_,
                            encoded);
                } else {
                    const auto raw = ProtobufDynamicDataConverter::read_buffer_member(
                            *in_sample,
                            buffer_member_);
                    converter_->deserialize(raw.data(), raw.size(), *out_sample);
                }
            }

            output_sample_seq.push_back(out_sample.release());
            output_info_seq.push_back(out_info.release());
        }
    }

    void return_loan(
            std::vector<DynamicData*>& sample_seq,
            std::vector<SampleInfo*>& info_seq) override
    {
        for (auto* sample : sample_seq) {
            delete sample;
        }
        for (auto* info : info_seq) {
            delete info;
        }
        sample_seq.clear();
        info_seq.clear();
    }

private:
    DynamicType output_type_;
    std::string buffer_member_;
    TransformDirection direction_ = TransformDirection::Serialize;
    std::unique_ptr<ProtobufDynamicDataConverter> converter_;
};

class ProtobufTransformationPlugin : public rti::routing::transf::TransformationPlugin {
public:
    explicit ProtobufTransformationPlugin(const rti::routing::PropertySet&) {}

    rti::routing::transf::Transformation* create_transformation(
            const rti::routing::TypeInfo& input_type_info,
            const rti::routing::TypeInfo& output_type_info,
            const rti::routing::PropertySet& properties) override
    {
        return new ProtobufTransformation(input_type_info, output_type_info, properties);
    }

    void delete_transformation(rti::routing::transf::Transformation* transformation) override
    {
        delete transformation;
    }

    rti::config::LibraryVersion get_version() const override
    {
        return rti::config::LibraryVersion(1, 0, 0, '0');
    }
};

} // namespace

struct RTI_RoutingServiceTransformationPlugin*
RTI_TSFM_ProtobufTransformationPlugin_create(
        const struct RTI_RoutingServiceProperties* native_properties,
        RTI_RoutingServiceEnvironment* environment)
{
    rti::routing::PropertySet properties;
    rti::routing::PropertyAdapter::add_properties_from_native(
            properties,
            native_properties);
    try {
        return rti::routing::transf::detail::TransformationPluginForwarder::create_plugin(
                new ProtobufTransformationPlugin(properties));
    } catch (const std::exception& ex) {
        RTI_RoutingServiceEnvironment_set_error(environment, "%s", ex.what());
    } catch (...) {
        RTI_RoutingServiceEnvironment_set_error(
                environment,
                "Unexpected exception creating ProtobufTransformationPlugin");
    }
    return nullptr;
}
