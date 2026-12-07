/**
 * @file ProtobufDynamicDataConverter.cpp
 * @brief Reflective conversion engine mapping DDS DynamicData structs, unions,
 *        sequences, and maps to and from Protocol Buffers v3 DynamicMessage
 *        instances (binary wire format or canonical Proto3 JSON).
 */

#include "ProtobufDynamicDataConverter.hpp"

#include <dds/core/xtypes/AliasType.hpp>
#include <dds/core/xtypes/CollectionTypes.hpp>
#include <dds/core/xtypes/EnumType.hpp>
#include <dds/core/xtypes/StructType.hpp>
#include <dds/core/xtypes/UnionType.hpp>

#include <google/protobuf/util/json_util.h>

#ifdef GetMessage
#undef GetMessage
#endif

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace rti::gateway::protobuf {
namespace {

using dds::core::xtypes::CollectionType;
using dds::core::xtypes::DynamicData;
using dds::core::xtypes::DynamicType;
using dds::core::xtypes::EnumType;
using dds::core::xtypes::StructType;
using dds::core::xtypes::TypeKind;
using dds::core::xtypes::UnionType;
using google::protobuf::Descriptor;
using google::protobuf::EnumValueDescriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::Message;
using google::protobuf::OneofDescriptor;
using google::protobuf::Reflection;

/** Resolves any IDL typedef/alias chain to its underlying concrete DynamicType. */
const DynamicType& unwrap_alias(const DynamicType& type)
{
    return rti::core::xtypes::resolve_alias(type);
}

/** Returns true when `raw_type` is a sequence or array of 8-bit byte/char elements. */
bool is_byte_collection(const DynamicType& raw_type)
{
    const auto& resolved_type = unwrap_alias(raw_type);
    if (resolved_type.kind() != TypeKind::SEQUENCE_TYPE &&
        resolved_type.kind() != TypeKind::ARRAY_TYPE) {
        return false;
    }
    const auto& element_type = unwrap_alias(
            static_cast<const CollectionType&>(resolved_type).content_type());
    const auto element_kind = element_type.kind();
    return element_kind == TypeKind::OCTET_TYPE || element_kind == TypeKind::UINT_8_TYPE ||
           element_kind == TypeKind::CHAR_8_TYPE || element_kind == TypeKind::INT_8_TYPE;
}

/** Splits a dot-delimited member path (e.g. `"payload.data"`) into path segments. */
std::vector<std::string> split_member_path(const std::string& member_path)
{
    std::vector<std::string> segments;
    std::stringstream path_stream(member_path);
    std::string segment;
    while (std::getline(path_stream, segment, '.')) {
        if (!segment.empty()) {
            segments.push_back(segment);
        }
    }
    if (segments.empty()) {
        throw std::invalid_argument("buffer_member cannot be empty");
    }
    return segments;
}

/** Walks `segments` from `root_type` and returns the leaf member's DynamicType. */
const DynamicType& resolve_member_type(
        const DynamicType& root_type,
        const std::vector<std::string>& segments)
{
    const DynamicType* current_type = &unwrap_alias(root_type);
    for (const auto& segment : segments) {
        if (current_type->kind() != TypeKind::STRUCTURE_TYPE) {
            throw std::invalid_argument("Intermediate path segment is not a struct: " + segment);
        }
        const auto& struct_type = static_cast<const StructType&>(*current_type);
        current_type = &unwrap_alias(struct_type.member(segment).type());
    }
    return *current_type;
}

/** Reads raw bytes from a string or byte-sequence/array member on `sample`. */
std::vector<std::uint8_t> read_bytes_from_member(
        const DynamicData& sample,
        const std::string& member_name,
        const DynamicType& member_type)
{
    const auto& resolved_type = unwrap_alias(member_type);
    if (resolved_type.kind() == TypeKind::STRING_TYPE) {
        const auto text = sample.value<std::string>(member_name);
        return std::vector<std::uint8_t>(text.begin(), text.end());
    }
    if (!is_byte_collection(resolved_type)) {
        throw std::invalid_argument(
                "Member '" + member_name + "' is not a byte sequence/array or string");
    }
    const auto& element_type = unwrap_alias(
            static_cast<const CollectionType&>(resolved_type).content_type());
    if (element_type.kind() == TypeKind::OCTET_TYPE ||
        element_type.kind() == TypeKind::UINT_8_TYPE) {
        return sample.get_values<std::uint8_t>(member_name);
    }
    const auto chars = sample.get_values<char>(member_name);
    std::vector<std::uint8_t> bytes(chars.size());
    if (!chars.empty()) {
        std::memcpy(bytes.data(), chars.data(), chars.size());
    }
    return bytes;
}

/** Writes raw bytes into a string or byte-sequence/array member on `sample`. */
void write_bytes_to_member(
        DynamicData& sample,
        const std::string& member_name,
        const DynamicType& member_type,
        const std::vector<std::uint8_t>& bytes)
{
    const auto& resolved_type = unwrap_alias(member_type);
    if (resolved_type.kind() == TypeKind::STRING_TYPE) {
        sample.value<std::string>(
                member_name,
                std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        return;
    }
    if (!is_byte_collection(resolved_type)) {
        throw std::invalid_argument(
                "Member '" + member_name + "' is not a byte sequence/array or string");
    }
    const auto& element_type = unwrap_alias(
            static_cast<const CollectionType&>(resolved_type).content_type());
    if (element_type.kind() == TypeKind::OCTET_TYPE ||
        element_type.kind() == TypeKind::UINT_8_TYPE) {
        sample.set_values<std::uint8_t>(member_name, bytes);
        return;
    }
    std::vector<char> chars(bytes.size());
    if (!bytes.empty()) {
        std::memcpy(chars.data(), bytes.data(), bytes.size());
    }
    sample.set_values<char>(member_name, chars);
}

int64_t read_dds_int(const DynamicData& dds_sample, const std::string& member_name, TypeKind type_kind)
{
    switch (type_kind.underlying()) {
    case TypeKind::INT_8_TYPE: return dds_sample.value<int8_t>(member_name);
    case TypeKind::CHAR_8_TYPE: return dds_sample.value<char>(member_name);
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: return dds_sample.value<uint8_t>(member_name);
    case TypeKind::INT_16_TYPE: return dds_sample.value<int16_t>(member_name);
    case TypeKind::UINT_16_TYPE: return dds_sample.value<uint16_t>(member_name);
    case TypeKind::INT_32_TYPE:
    case TypeKind::ENUMERATION_TYPE: return dds_sample.value<int32_t>(member_name);
    case TypeKind::UINT_32_TYPE: return dds_sample.value<uint32_t>(member_name);
    case TypeKind::INT_64_TYPE: return dds_sample.value<int64_t>(member_name);
    case TypeKind::UINT_64_TYPE: return static_cast<int64_t>(dds_sample.value<uint64_t>(member_name));
    default:
        throw std::invalid_argument("Unsupported integer conversion for member: " + member_name);
    }
}

uint64_t read_dds_uint(const DynamicData& dds_sample, const std::string& member_name, TypeKind type_kind)
{
    switch (type_kind.underlying()) {
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: return dds_sample.value<uint8_t>(member_name);
    case TypeKind::INT_8_TYPE: return static_cast<uint64_t>(dds_sample.value<int8_t>(member_name));
    case TypeKind::CHAR_8_TYPE: return static_cast<uint64_t>(static_cast<unsigned char>(dds_sample.value<char>(member_name)));
    case TypeKind::UINT_16_TYPE: return dds_sample.value<uint16_t>(member_name);
    case TypeKind::INT_16_TYPE: return static_cast<uint64_t>(dds_sample.value<int16_t>(member_name));
    case TypeKind::UINT_32_TYPE: return dds_sample.value<uint32_t>(member_name);
    case TypeKind::INT_32_TYPE: return static_cast<uint64_t>(dds_sample.value<int32_t>(member_name));
    case TypeKind::UINT_64_TYPE: return dds_sample.value<uint64_t>(member_name);
    case TypeKind::INT_64_TYPE: return static_cast<uint64_t>(dds_sample.value<int64_t>(member_name));
    default:
        throw std::invalid_argument("Unsupported unsigned conversion for member: " + member_name);
    }
}

double read_dds_double(const DynamicData& dds_sample, const std::string& member_name, TypeKind type_kind)
{
    if (type_kind == TypeKind::FLOAT_64_TYPE) return dds_sample.value<double>(member_name);
    if (type_kind == TypeKind::FLOAT_32_TYPE) return dds_sample.value<float>(member_name);
    return static_cast<double>(read_dds_int(dds_sample, member_name, type_kind));
}

void write_dds_int(DynamicData& dds_sample, const std::string& member_name, TypeKind type_kind, int64_t value)
{
    switch (type_kind.underlying()) {
    case TypeKind::INT_8_TYPE: dds_sample.value<int8_t>(member_name, static_cast<int8_t>(value)); break;
    case TypeKind::CHAR_8_TYPE: dds_sample.value<char>(member_name, static_cast<char>(value)); break;
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: dds_sample.value<uint8_t>(member_name, static_cast<uint8_t>(value)); break;
    case TypeKind::INT_16_TYPE: dds_sample.value<int16_t>(member_name, static_cast<int16_t>(value)); break;
    case TypeKind::UINT_16_TYPE: dds_sample.value<uint16_t>(member_name, static_cast<uint16_t>(value)); break;
    case TypeKind::INT_32_TYPE:
    case TypeKind::ENUMERATION_TYPE: dds_sample.value<int32_t>(member_name, static_cast<int32_t>(value)); break;
    case TypeKind::UINT_32_TYPE: dds_sample.value<uint32_t>(member_name, static_cast<uint32_t>(value)); break;
    case TypeKind::INT_64_TYPE: dds_sample.value<int64_t>(member_name, value); break;
    case TypeKind::UINT_64_TYPE: dds_sample.value<uint64_t>(member_name, static_cast<uint64_t>(value)); break;
    default:
        throw std::invalid_argument("Unsupported integer target for member: " + member_name);
    }
}

void write_dds_uint(DynamicData& dds_sample, const std::string& member_name, TypeKind type_kind, uint64_t value)
{
    write_dds_int(dds_sample, member_name, type_kind, static_cast<int64_t>(value));
}

void dds_to_pb_message(
        const DynamicData& dds_sample,
        Message& proto_msg,
        google::protobuf::DynamicMessageFactory& message_factory);
void pb_to_dds_message(const Message& proto_msg, DynamicData& dds_sample);

void set_singular_pb_field(
        const DynamicData& dds_sample,
        const std::string& member_name,
        const DynamicType& raw_member_type,
        Message& proto_msg,
        const FieldDescriptor* field_desc,
        google::protobuf::DynamicMessageFactory& message_factory)
{
    const auto* reflection = proto_msg.GetReflection();
    const auto& member_type = unwrap_alias(raw_member_type);
    const auto type_kind = member_type.kind();

    switch (field_desc->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        reflection->SetInt32(&proto_msg, field_desc, static_cast<int32_t>(read_dds_int(dds_sample, member_name, type_kind)));
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        reflection->SetInt64(&proto_msg, field_desc, read_dds_int(dds_sample, member_name, type_kind));
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        reflection->SetUInt32(&proto_msg, field_desc, static_cast<uint32_t>(read_dds_uint(dds_sample, member_name, type_kind)));
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        reflection->SetUInt64(&proto_msg, field_desc, read_dds_uint(dds_sample, member_name, type_kind));
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        reflection->SetDouble(&proto_msg, field_desc, read_dds_double(dds_sample, member_name, type_kind));
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        reflection->SetFloat(&proto_msg, field_desc, static_cast<float>(read_dds_double(dds_sample, member_name, type_kind)));
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        reflection->SetBool(&proto_msg, field_desc, dds_sample.value<bool>(member_name));
        break;
    case FieldDescriptor::CPPTYPE_ENUM: {
        const int enum_number = static_cast<int>(read_dds_int(dds_sample, member_name, type_kind));
        const auto* enum_value = field_desc->enum_type()->FindValueByNumber(enum_number);
        if (enum_value != nullptr) {
            reflection->SetEnum(&proto_msg, field_desc, enum_value);
        } else {
            reflection->SetEnumValue(&proto_msg, field_desc, enum_number);
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING:
        if (field_desc->type() == FieldDescriptor::TYPE_BYTES && is_byte_collection(member_type)) {
            const auto bytes = read_bytes_from_member(dds_sample, member_name, member_type);
            reflection->SetString(
                    &proto_msg,
                    field_desc,
                    std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        } else {
            reflection->SetString(&proto_msg, field_desc, dds_sample.value<std::string>(member_name));
        }
        break;
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData nested_sample = dds_sample.value<DynamicData>(member_name);
        Message* nested_msg = reflection->MutableMessage(&proto_msg, field_desc, &message_factory);
        dds_to_pb_message(nested_sample, *nested_msg, message_factory);
        break;
    }
    }
}

void add_repeated_pb_elements(
        const DynamicData& dds_sample,
        const std::string& member_name,
        const DynamicType& raw_member_type,
        Message& proto_msg,
        const FieldDescriptor* field_desc,
        google::protobuf::DynamicMessageFactory& message_factory)
{
    const auto* reflection = proto_msg.GetReflection();
    const auto& collection_type = static_cast<const CollectionType&>(unwrap_alias(raw_member_type));
    const auto& element_type = unwrap_alias(collection_type.content_type());
    const auto element_kind = element_type.kind();

    // Protobuf map<K, V> maps to DDS sequence<MapPair> with {key, value} fields
    if (field_desc->is_map()) {
        DynamicData sequence_data = dds_sample.value<DynamicData>(member_name);
        const uint32_t element_count = sequence_data.member_count();
        const auto* key_field = field_desc->message_type()->FindFieldByName("key");
        const auto* value_field = field_desc->message_type()->FindFieldByName("value");
        const auto& pair_struct = static_cast<const StructType&>(element_type);
        for (uint32_t index = 1; index <= element_count; ++index) {
            DynamicData pair_sample = sequence_data.value<DynamicData>(index);
            Message* map_entry = reflection->AddMessage(&proto_msg, field_desc, &message_factory);
            set_singular_pb_field(pair_sample, "key", pair_struct.member("key").type(), *map_entry, key_field, message_factory);
            set_singular_pb_field(pair_sample, "value", pair_struct.member("value").type(), *map_entry, value_field, message_factory);
        }
        return;
    }

    switch (field_desc->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        for (auto item : dds_sample.get_values<int32_t>(member_name)) reflection->AddInt32(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        for (auto item : dds_sample.get_values<int64_t>(member_name)) reflection->AddInt64(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        for (auto item : dds_sample.get_values<uint32_t>(member_name)) reflection->AddUInt32(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        for (auto item : dds_sample.get_values<uint64_t>(member_name)) reflection->AddUInt64(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        for (auto item : dds_sample.get_values<double>(member_name)) reflection->AddDouble(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        for (auto item : dds_sample.get_values<float>(member_name)) reflection->AddFloat(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_BOOL: {
        DynamicData sequence_data = dds_sample.value<DynamicData>(member_name);
        for (uint32_t index = 1; index <= sequence_data.member_count(); ++index) {
            reflection->AddBool(&proto_msg, field_desc, sequence_data.value<bool>(index));
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_ENUM:
        for (auto item : dds_sample.get_values<int32_t>(member_name)) reflection->AddEnumValue(&proto_msg, field_desc, item);
        break;
    case FieldDescriptor::CPPTYPE_STRING: {
        DynamicData sequence_data = dds_sample.value<DynamicData>(member_name);
        for (uint32_t index = 1; index <= sequence_data.member_count(); ++index) {
            reflection->AddString(&proto_msg, field_desc, sequence_data.value<std::string>(index));
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        if (element_kind != TypeKind::STRUCTURE_TYPE && element_kind != TypeKind::UNION_TYPE) {
            throw std::invalid_argument("Repeated message field requires struct/union sequence: " + member_name);
        }
        DynamicData sequence_data = dds_sample.value<DynamicData>(member_name);
        const uint32_t element_count = sequence_data.member_count();
        for (uint32_t index = 1; index <= element_count; ++index) {
            DynamicData element_sample = sequence_data.value<DynamicData>(index);
            Message* nested_msg = reflection->AddMessage(&proto_msg, field_desc, &message_factory);
            dds_to_pb_message(element_sample, *nested_msg, message_factory);
        }
        break;
    }
    }
}

void dds_to_pb_message(
        const DynamicData& dds_sample,
        Message& proto_msg,
        google::protobuf::DynamicMessageFactory& message_factory)
{
    const auto* msg_descriptor = proto_msg.GetDescriptor();
    const auto& raw_type = unwrap_alias(dds_sample.type());

    if (raw_type.kind() == TypeKind::UNION_TYPE) {
        const auto& union_type = static_cast<const UnionType&>(raw_type);
        const auto active_label = dds_sample.get_discriminator();
        const auto member_index = union_type.find_member_by_label(active_label);
        if (member_index == UnionType::INVALID_INDEX) {
            return;
        }
        const auto& member = union_type.member(member_index);
        const std::string member_name(member.name().c_str());
        const auto* field_desc = msg_descriptor->FindFieldByName(member_name);
        if (field_desc != nullptr) {
            set_singular_pb_field(dds_sample, member_name, member.type(), proto_msg, field_desc, message_factory);
        }
        return;
    }

    if (raw_type.kind() != TypeKind::STRUCTURE_TYPE) {
        throw std::invalid_argument("DDS sample passed to Protobuf converter must be a struct or union");
    }

    const auto& struct_type = static_cast<const StructType&>(raw_type);
    for (std::size_t index = 0; index < struct_type.member_count(); ++index) {
        const auto& member = struct_type.member(static_cast<uint32_t>(index));
        const std::string member_name(member.name().c_str());
        if (!dds_sample.member_exists(member_name)) {
            continue;
        }
        const auto& member_type = unwrap_alias(member.type());

        // Support IDL union member matching a proto3 `oneof` block by name
        if (member_type.kind() == TypeKind::UNION_TYPE &&
            msg_descriptor->FindFieldByName(member_name) == nullptr) {
            const auto* oneof_desc = msg_descriptor->FindOneofByName(member_name);
            if (oneof_desc != nullptr) {
                DynamicData union_sample = dds_sample.value<DynamicData>(member_name);
                dds_to_pb_message(union_sample, proto_msg, message_factory);
                continue;
            }
        }

        const auto* field_desc = msg_descriptor->FindFieldByName(member_name);
        if (field_desc == nullptr) {
            continue;
        }
        if (field_desc->is_repeated()) {
            add_repeated_pb_elements(dds_sample, member_name, member_type, proto_msg, field_desc, message_factory);
        } else {
            set_singular_pb_field(dds_sample, member_name, member_type, proto_msg, field_desc, message_factory);
        }
    }
}

void set_singular_dds_member(
        const Message& proto_msg,
        const FieldDescriptor* field_desc,
        DynamicData& dds_sample,
        const std::string& member_name,
        const DynamicType& raw_member_type)
{
    const auto* reflection = proto_msg.GetReflection();
    const auto& member_type = unwrap_alias(raw_member_type);
    const auto type_kind = member_type.kind();

    switch (field_desc->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        write_dds_int(dds_sample, member_name, type_kind, reflection->GetInt32(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        write_dds_int(dds_sample, member_name, type_kind, reflection->GetInt64(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        write_dds_uint(dds_sample, member_name, type_kind, reflection->GetUInt32(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        write_dds_uint(dds_sample, member_name, type_kind, reflection->GetUInt64(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        if (type_kind == TypeKind::FLOAT_32_TYPE) {
            dds_sample.value<float>(member_name, static_cast<float>(reflection->GetDouble(proto_msg, field_desc)));
        } else {
            dds_sample.value<double>(member_name, reflection->GetDouble(proto_msg, field_desc));
        }
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        if (type_kind == TypeKind::FLOAT_64_TYPE) {
            dds_sample.value<double>(member_name, reflection->GetFloat(proto_msg, field_desc));
        } else {
            dds_sample.value<float>(member_name, reflection->GetFloat(proto_msg, field_desc));
        }
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        dds_sample.value<bool>(member_name, reflection->GetBool(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_ENUM:
        write_dds_int(dds_sample, member_name, type_kind, reflection->GetEnumValue(proto_msg, field_desc));
        break;
    case FieldDescriptor::CPPTYPE_STRING: {
        const std::string text_value = reflection->GetString(proto_msg, field_desc);
        if (is_byte_collection(member_type)) {
            write_bytes_to_member(
                    dds_sample,
                    member_name,
                    member_type,
                    std::vector<std::uint8_t>(text_value.begin(), text_value.end()));
        } else {
            dds_sample.value<std::string>(member_name, text_value);
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData nested_sample(member_type);
        pb_to_dds_message(reflection->GetMessage(proto_msg, field_desc), nested_sample);
        dds_sample.value<DynamicData>(member_name, nested_sample);
        break;
    }
    }
}

void set_repeated_dds_member(
        const Message& proto_msg,
        const FieldDescriptor* field_desc,
        DynamicData& dds_sample,
        const std::string& member_name,
        const DynamicType& raw_member_type)
{
    const auto* reflection = proto_msg.GetReflection();
    const int element_count = reflection->FieldSize(proto_msg, field_desc);
    if (element_count == 0) {
        return;
    }
    const auto& collection_type = static_cast<const CollectionType&>(unwrap_alias(raw_member_type));
    const auto& element_type = unwrap_alias(collection_type.content_type());

    if (field_desc->is_map()) {
        DynamicData sequence_data(collection_type);
        const auto* key_field = field_desc->message_type()->FindFieldByName("key");
        const auto* value_field = field_desc->message_type()->FindFieldByName("value");
        const auto& pair_struct = static_cast<const StructType&>(element_type);
        for (int index = 0; index < element_count; ++index) {
            const auto& map_entry = reflection->GetRepeatedMessage(proto_msg, field_desc, index);
            DynamicData pair_sample(element_type);
            set_singular_dds_member(map_entry, key_field, pair_sample, "key", pair_struct.member("key").type());
            set_singular_dds_member(map_entry, value_field, pair_sample, "value", pair_struct.member("value").type());
            sequence_data.value<DynamicData>(static_cast<uint32_t>(index + 1), pair_sample);
        }
        dds_sample.value<DynamicData>(member_name, sequence_data);
        return;
    }

    switch (field_desc->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32: {
        std::vector<int32_t> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedInt32(proto_msg, field_desc, index);
        }
        dds_sample.set_values<int32_t>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_INT64: {
        std::vector<int64_t> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedInt64(proto_msg, field_desc, index);
        }
        dds_sample.set_values<int64_t>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_UINT32: {
        std::vector<uint32_t> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedUInt32(proto_msg, field_desc, index);
        }
        dds_sample.set_values<uint32_t>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_UINT64: {
        std::vector<uint64_t> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedUInt64(proto_msg, field_desc, index);
        }
        dds_sample.set_values<uint64_t>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_DOUBLE: {
        std::vector<double> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedDouble(proto_msg, field_desc, index);
        }
        dds_sample.set_values<double>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_FLOAT: {
        std::vector<float> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedFloat(proto_msg, field_desc, index);
        }
        dds_sample.set_values<float>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_BOOL: {
        DynamicData sequence_data(collection_type);
        for (int index = 0; index < element_count; ++index) {
            sequence_data.value<bool>(static_cast<uint32_t>(index + 1), reflection->GetRepeatedBool(proto_msg, field_desc, index));
        }
        dds_sample.value<DynamicData>(member_name, sequence_data);
        break;
    }
    case FieldDescriptor::CPPTYPE_ENUM: {
        std::vector<int32_t> values(static_cast<std::size_t>(element_count));
        for (int index = 0; index < element_count; ++index) {
            values[static_cast<std::size_t>(index)] = reflection->GetRepeatedEnumValue(proto_msg, field_desc, index);
        }
        dds_sample.set_values<int32_t>(member_name, values);
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING: {
        DynamicData sequence_data(collection_type);
        for (int index = 0; index < element_count; ++index) {
            sequence_data.value<std::string>(static_cast<uint32_t>(index + 1), reflection->GetRepeatedString(proto_msg, field_desc, index));
        }
        dds_sample.value<DynamicData>(member_name, sequence_data);
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData sequence_data(collection_type);
        for (int index = 0; index < element_count; ++index) {
            DynamicData element_sample(element_type);
            pb_to_dds_message(reflection->GetRepeatedMessage(proto_msg, field_desc, index), element_sample);
            sequence_data.value<DynamicData>(static_cast<uint32_t>(index + 1), element_sample);
        }
        dds_sample.value<DynamicData>(member_name, sequence_data);
        break;
    }
    }
}

void pb_to_dds_message(const Message& proto_msg, DynamicData& dds_sample)
{
    const auto* msg_descriptor = proto_msg.GetDescriptor();
    const auto* reflection = proto_msg.GetReflection();
    const auto& raw_type = unwrap_alias(dds_sample.type());

    if (raw_type.kind() == TypeKind::UNION_TYPE) {
        const auto& union_type = static_cast<const UnionType&>(raw_type);
        for (std::size_t index = 0; index < union_type.member_count(); ++index) {
            const auto& member = union_type.member(static_cast<uint32_t>(index));
            const std::string member_name(member.name().c_str());
            const auto* field_desc = msg_descriptor->FindFieldByName(member_name);
            if (field_desc != nullptr && !field_desc->is_repeated() && reflection->HasField(proto_msg, field_desc)) {
                set_singular_dds_member(proto_msg, field_desc, dds_sample, member_name, member.type());
                return;
            }
        }
        return;
    }

    if (raw_type.kind() != TypeKind::STRUCTURE_TYPE) {
        throw std::invalid_argument("Target DDS DynamicData must be a struct or union");
    }

    const auto& struct_type = static_cast<const StructType&>(raw_type);
    for (std::size_t index = 0; index < struct_type.member_count(); ++index) {
        const auto& member = struct_type.member(static_cast<uint32_t>(index));
        const std::string member_name(member.name().c_str());
        const auto& member_type = unwrap_alias(member.type());

        if (member_type.kind() == TypeKind::UNION_TYPE &&
            msg_descriptor->FindFieldByName(member_name) == nullptr) {
            const auto* oneof_desc = msg_descriptor->FindOneofByName(member_name);
            if (oneof_desc != nullptr && reflection->HasOneof(proto_msg, oneof_desc)) {
                DynamicData union_sample(member_type);
                pb_to_dds_message(proto_msg, union_sample);
                dds_sample.value<DynamicData>(member_name, union_sample);
                continue;
            }
        }

        const auto* field_desc = msg_descriptor->FindFieldByName(member_name);
        if (field_desc == nullptr) {
            continue;
        }
        if (field_desc->is_repeated()) {
            set_repeated_dds_member(proto_msg, field_desc, dds_sample, member_name, member_type);
        } else if (field_desc->has_presence()) {
            if (reflection->HasField(proto_msg, field_desc)) {
                set_singular_dds_member(proto_msg, field_desc, dds_sample, member_name, member_type);
            }
        } else {
            // Implicit presence in Proto3: always copy scalar value (default or set value)
            set_singular_dds_member(proto_msg, field_desc, dds_sample, member_name, member_type);
        }
    }
}

} // namespace

ProtobufDynamicDataConverter::ProtobufDynamicDataConverter(
        const std::string& descriptor_file,
        const std::string& message_type,
        WireFormat wire_format)
{
    std::ifstream file_stream(descriptor_file, std::ios::binary);
    if (!file_stream) {
        throw std::runtime_error("Cannot open Protobuf descriptor_file: " + descriptor_file);
    }
    google::protobuf::FileDescriptorSet descriptor_set;
    if (!descriptor_set.ParseFromIstream(&file_stream)) {
        throw std::runtime_error("Invalid FileDescriptorSet in: " + descriptor_file);
    }
    initialize_from_set(descriptor_set, message_type, wire_format);
}

ProtobufDynamicDataConverter ProtobufDynamicDataConverter::from_descriptor_set(
        const google::protobuf::FileDescriptorSet& descriptor_set,
        const std::string& message_type,
        WireFormat wire_format)
{
    ProtobufDynamicDataConverter converter;
    converter.initialize_from_set(descriptor_set, message_type, wire_format);
    return converter;
}

void ProtobufDynamicDataConverter::initialize_from_set(
        const google::protobuf::FileDescriptorSet& descriptor_set,
        const std::string& message_type,
        WireFormat wire_format)
{
    descriptor_pool_ = std::make_shared<google::protobuf::DescriptorPool>();
    for (const auto& file_proto : descriptor_set.file()) {
        if (descriptor_pool_->FindFileByName(file_proto.name()) != nullptr) {
            continue;
        }
        if (descriptor_pool_->BuildFile(file_proto) == nullptr) {
            throw std::runtime_error(
                    "Failed to build Protobuf descriptor for file: " + file_proto.name());
        }
    }
    message_type_ = message_type;
    if (!message_type_.empty() && message_type_.front() == '.') {
        message_type_.erase(0, 1);
    }
    message_descriptor_ = descriptor_pool_->FindMessageTypeByName(message_type_);
    if (message_descriptor_ == nullptr) {
        throw std::runtime_error(
                "Protobuf message type '" + message_type_ + "' not found in descriptor set");
    }
    message_factory_ = std::make_shared<google::protobuf::DynamicMessageFactory>(descriptor_pool_.get());
    wire_format_ = wire_format;
}

std::string ProtobufDynamicDataConverter::derive_protobuf_type_name(
        const std::string& dds_type_name)
{
    std::string derived_name;
    derived_name.reserve(dds_type_name.size());
    for (std::size_t index = 0; index < dds_type_name.size(); ++index) {
        if (index + 1 < dds_type_name.size() &&
            dds_type_name[index] == ':' &&
            dds_type_name[index + 1] == ':') {
            if (!derived_name.empty()) {
                derived_name += '.';
            }
            ++index;
        } else {
            derived_name += dds_type_name[index];
        }
    }
    return derived_name;
}

std::vector<std::uint8_t> ProtobufDynamicDataConverter::serialize(
        const DynamicData& dds_sample) const
{
    std::unique_ptr<Message> proto_msg(message_factory_->GetPrototype(message_descriptor_)->New());
    dds_to_pb_message(dds_sample, *proto_msg, *message_factory_);

    std::string encoded_payload;
    if (wire_format_ == WireFormat::Json) {
        google::protobuf::util::JsonPrintOptions json_options;
        json_options.preserve_proto_field_names = false;
        const auto status = google::protobuf::util::MessageToJsonString(*proto_msg, &encoded_payload, json_options);
        if (!status.ok()) {
            throw std::runtime_error("Protobuf JSON serialization failed: " + std::string(status.message()));
        }
    } else {
        if (!proto_msg->SerializeToString(&encoded_payload)) {
            throw std::runtime_error("Protobuf binary serialization failed for " + message_type_);
        }
    }
    return std::vector<std::uint8_t>(encoded_payload.begin(), encoded_payload.end());
}

void ProtobufDynamicDataConverter::deserialize(
        const std::uint8_t* payload_bytes,
        std::size_t payload_size,
        DynamicData& dds_sample) const
{
    std::unique_ptr<Message> proto_msg(message_factory_->GetPrototype(message_descriptor_)->New());
    if (wire_format_ == WireFormat::Json) {
        google::protobuf::util::JsonParseOptions json_options;
        json_options.ignore_unknown_fields = true;
        const std::string json_text(reinterpret_cast<const char*>(payload_bytes), payload_size);
        const auto status = google::protobuf::util::JsonStringToMessage(json_text, proto_msg.get(), json_options);
        if (!status.ok()) {
            throw std::runtime_error(
                    "Protobuf JSON deserialization failed: " + std::string(status.message()));
        }
    } else {
        if (!proto_msg->ParseFromArray(payload_bytes, static_cast<int>(payload_size))) {
            throw std::runtime_error("Protobuf binary deserialization failed for " + message_type_);
        }
    }
    dds_sample.clear_all_members();
    pb_to_dds_message(*proto_msg, dds_sample);
}

std::vector<std::uint8_t> ProtobufDynamicDataConverter::read_buffer_member(
        const DynamicData& envelope_sample,
        const std::string& buffer_member_path)
{
    const auto segments = split_member_path(buffer_member_path);
    const auto& leaf_type = resolve_member_type(envelope_sample.type(), segments);
    if (segments.size() == 1) {
        return read_bytes_from_member(envelope_sample, segments[0], leaf_type);
    }
    DynamicData nested_sample = envelope_sample.value<DynamicData>(segments[0]);
    for (std::size_t index = 1; index + 1 < segments.size(); ++index) {
        nested_sample = nested_sample.value<DynamicData>(segments[index]);
    }
    return read_bytes_from_member(nested_sample, segments.back(), leaf_type);
}

void ProtobufDynamicDataConverter::write_buffer_member(
        DynamicData& envelope_sample,
        const std::string& buffer_member_path,
        const std::vector<std::uint8_t>& payload_bytes)
{
    const auto segments = split_member_path(buffer_member_path);
    const auto& leaf_type = resolve_member_type(envelope_sample.type(), segments);
    if (segments.size() == 1) {
        write_bytes_to_member(envelope_sample, segments[0], leaf_type, payload_bytes);
        return;
    }

    auto root_loan = envelope_sample.loan_value(segments[0]);
    std::vector<rti::core::xtypes::LoanedDynamicData> nested_loans;
    nested_loans.reserve(segments.size() - 2);
    rti::core::xtypes::LoanedDynamicData* active_loan = &root_loan;
    for (std::size_t index = 1; index + 1 < segments.size(); ++index) {
        nested_loans.push_back(active_loan->get().loan_value(segments[index]));
        active_loan = &nested_loans.back();
    }
    write_bytes_to_member(active_loan->get(), segments.back(), leaf_type, payload_bytes);
}

} // namespace rti::gateway::protobuf
