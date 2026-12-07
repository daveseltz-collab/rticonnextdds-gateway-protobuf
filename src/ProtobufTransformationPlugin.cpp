/**
 * @file ProtobufTransformationPlugin.cpp
 * @brief RTI Routing Service TransformationPlugin implementation bridging
 *        structured DDS DynamicData types and byte-envelope payloads using
 *        Protocol Buffers v3 reflection.
 */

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

std::string to_lowercase(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string get_required_property(
        const rti::routing::PropertySet& properties,
        const char* property_name)
{
    const auto found = properties.find(property_name);
    if (found == properties.end() || found->second.empty()) {
        throw std::invalid_argument(
                std::string("Missing required transformation property: ") + property_name);
    }
    return found->second;
}

std::string get_optional_property(
        const rti::routing::PropertySet& properties,
        const char* property_name,
        const std::string& default_value = {})
{
    const auto found = properties.find(property_name);
    return found == properties.end() ? default_value : found->second;
}

enum class TransformDirection {
    Serialize,   ///< Structured DDS DynamicData -> Protobuf bytes in envelope buffer_member.
    Deserialize  ///< Protobuf bytes in envelope buffer_member -> Structured DDS DynamicData.
};

/**
 * @brief Per-route transformation instance configured via `<transformation>` XML properties.
 */
class ProtobufTransformation : public rti::routing::transf::DynamicDataTransformation {
public:
    ProtobufTransformation(
            const rti::routing::TypeInfo& input_type_info,
            const rti::routing::TypeInfo& output_type_info,
            const rti::routing::PropertySet& properties)
        : output_type_(output_type_info.dynamic_type()),
          buffer_member_path_(get_required_property(properties, "buffer_member"))
    {
        const auto transform_mode = to_lowercase(get_required_property(properties, "transform_type"));
        if (transform_mode == "serialize") {
            direction_ = TransformDirection::Serialize;
        } else if (transform_mode == "deserialize") {
            direction_ = TransformDirection::Deserialize;
        } else {
            throw std::invalid_argument(
                    "Invalid transform_type '" + transform_mode +
                    "' (expected 'serialize' or 'deserialize')");
        }

        const auto wire_mode = to_lowercase(get_optional_property(properties, "wire_format", "binary"));
        WireFormat wire_format = WireFormat::Binary;
        if (wire_mode == "binary" || wire_mode == "protobuf") {
            wire_format = WireFormat::Binary;
        } else if (wire_mode == "json") {
            wire_format = WireFormat::Json;
        } else {
            throw std::invalid_argument(
                    "Invalid wire_format '" + wire_mode + "' (expected 'binary' or 'json')");
        }

        const auto descriptor_file = get_required_property(properties, "descriptor_file");
        const std::string structured_dds_type = direction_ == TransformDirection::Serialize
                ? input_type_info.type_name()
                : output_type_info.type_name();
        auto message_type = get_optional_property(properties, "message_type");
        if (message_type.empty()) {
            message_type = ProtobufDynamicDataConverter::derive_protobuf_type_name(structured_dds_type);
        }

        converter_ = std::make_unique<ProtobufDynamicDataConverter>(
                descriptor_file,
                message_type,
                wire_format);
    }

    void transform(
            std::vector<DynamicData*>& output_samples,
            std::vector<SampleInfo*>& output_infos,
            const std::vector<DynamicData*>& input_samples,
            const std::vector<SampleInfo*>& input_infos) override
    {
        output_samples.reserve(input_samples.size());
        output_infos.reserve(input_infos.size());

        for (std::size_t index = 0; index < input_samples.size(); ++index) {
            const auto* input_sample = input_samples[index];
            const auto* input_info = index < input_infos.size() ? input_infos[index] : nullptr;

            auto output_sample = std::make_unique<DynamicData>(output_type_);
            auto output_info = input_info != nullptr
                    ? std::make_unique<SampleInfo>(*input_info)
                    : std::make_unique<SampleInfo>();

            const bool is_valid_data = input_info == nullptr || input_info->valid();
            if (is_valid_data && input_sample != nullptr) {
                if (direction_ == TransformDirection::Serialize) {
                    const auto encoded_bytes = converter_->serialize(*input_sample);
                    ProtobufDynamicDataConverter::write_buffer_member(
                            *output_sample,
                            buffer_member_path_,
                            encoded_bytes);
                } else {
                    const auto raw_bytes = ProtobufDynamicDataConverter::read_buffer_member(
                            *input_sample,
                            buffer_member_path_);
                    converter_->deserialize(raw_bytes.data(), raw_bytes.size(), *output_sample);
                }
            }

            output_samples.push_back(output_sample.release());
            output_infos.push_back(output_info.release());
        }
    }

    void return_loan(
            std::vector<DynamicData*>& loaned_samples,
            std::vector<SampleInfo*>& loaned_infos) override
    {
        for (auto* sample : loaned_samples) {
            delete sample;
        }
        for (auto* info : loaned_infos) {
            delete info;
        }
        loaned_samples.clear();
        loaned_infos.clear();
    }

private:
    DynamicType output_type_;
    std::string buffer_member_path_;
    TransformDirection direction_ = TransformDirection::Serialize;
    std::unique_ptr<ProtobufDynamicDataConverter> converter_;
};

/**
 * @brief Factory registered with RTI Routing Service to instantiate ProtobufTransformation objects.
 */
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
