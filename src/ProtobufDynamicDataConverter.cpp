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

const DynamicType& unwrap_alias(const DynamicType& type)
{
    return rti::core::xtypes::resolve_alias(type);
}

bool is_byte_collection(const DynamicType& raw_type)
{
    const auto& type = unwrap_alias(raw_type);
    if (type.kind() != TypeKind::SEQUENCE_TYPE && type.kind() != TypeKind::ARRAY_TYPE) {
        return false;
    }
    const auto& elem = unwrap_alias(static_cast<const CollectionType&>(type).content_type());
    const auto k = elem.kind();
    return k == TypeKind::OCTET_TYPE || k == TypeKind::UINT_8_TYPE ||
           k == TypeKind::CHAR_8_TYPE || k == TypeKind::INT_8_TYPE;
}

std::vector<std::string> split_member_path(const std::string& path)
{
    std::vector<std::string> parts;
    std::stringstream ss(path);
    std::string item;
    while (std::getline(ss, item, '.')) {
        if (!item.empty()) {
            parts.push_back(item);
        }
    }
    if (parts.empty()) {
        throw std::invalid_argument("buffer_member cannot be empty");
    }
    return parts;
}

const DynamicType& resolve_member_type(
        const DynamicType& root_type,
        const std::vector<std::string>& path)
{
    const DynamicType* current = &unwrap_alias(root_type);
    for (const auto& name : path) {
        if (current->kind() != TypeKind::STRUCTURE_TYPE) {
            throw std::invalid_argument("Intermediate path segment is not a struct: " + name);
        }
        const auto& st = static_cast<const StructType&>(*current);
        current = &unwrap_alias(st.member(name).type());
    }
    return *current;
}

std::vector<std::uint8_t> read_bytes_from_member(
        const DynamicData& sample,
        const std::string& member_name,
        const DynamicType& member_type)
{
    const auto& type = unwrap_alias(member_type);
    if (type.kind() == TypeKind::STRING_TYPE) {
        const auto s = sample.value<std::string>(member_name);
        return std::vector<std::uint8_t>(s.begin(), s.end());
    }
    if (!is_byte_collection(type)) {
        throw std::invalid_argument(
                "Member '" + member_name + "' is not a byte sequence/array or string");
    }
    const auto& elem = unwrap_alias(static_cast<const CollectionType&>(type).content_type());
    if (elem.kind() == TypeKind::OCTET_TYPE || elem.kind() == TypeKind::UINT_8_TYPE) {
        return sample.get_values<std::uint8_t>(member_name);
    }
    const auto chars = sample.get_values<char>(member_name);
    std::vector<std::uint8_t> out(chars.size());
    if (!chars.empty()) {
        std::memcpy(out.data(), chars.data(), chars.size());
    }
    return out;
}

void write_bytes_to_member(
        DynamicData& sample,
        const std::string& member_name,
        const DynamicType& member_type,
        const std::vector<std::uint8_t>& bytes)
{
    const auto& type = unwrap_alias(member_type);
    if (type.kind() == TypeKind::STRING_TYPE) {
        sample.value<std::string>(
                member_name,
                std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        return;
    }
    if (!is_byte_collection(type)) {
        throw std::invalid_argument(
                "Member '" + member_name + "' is not a byte sequence/array or string");
    }
    const auto& elem = unwrap_alias(static_cast<const CollectionType&>(type).content_type());
    if (elem.kind() == TypeKind::OCTET_TYPE || elem.kind() == TypeKind::UINT_8_TYPE) {
        sample.set_values<std::uint8_t>(member_name, bytes);
        return;
    }
    std::vector<char> chars(bytes.size());
    if (!bytes.empty()) {
        std::memcpy(chars.data(), bytes.data(), bytes.size());
    }
    sample.set_values<char>(member_name, chars);
}

int64_t read_dds_int(const DynamicData& dd, const std::string& name, TypeKind k)
{
    switch (k.underlying()) {
    case TypeKind::INT_8_TYPE: return dd.value<int8_t>(name);
    case TypeKind::CHAR_8_TYPE: return dd.value<char>(name);
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: return dd.value<uint8_t>(name);
    case TypeKind::INT_16_TYPE: return dd.value<int16_t>(name);
    case TypeKind::UINT_16_TYPE: return dd.value<uint16_t>(name);
    case TypeKind::INT_32_TYPE:
    case TypeKind::ENUMERATION_TYPE: return dd.value<int32_t>(name);
    case TypeKind::UINT_32_TYPE: return dd.value<uint32_t>(name);
    case TypeKind::INT_64_TYPE: return dd.value<int64_t>(name);
    case TypeKind::UINT_64_TYPE: return static_cast<int64_t>(dd.value<uint64_t>(name));
    default:
        throw std::invalid_argument("Unsupported integer conversion for member: " + name);
    }
}

uint64_t read_dds_uint(const DynamicData& dd, const std::string& name, TypeKind k)
{
    switch (k.underlying()) {
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: return dd.value<uint8_t>(name);
    case TypeKind::INT_8_TYPE: return static_cast<uint64_t>(dd.value<int8_t>(name));
    case TypeKind::CHAR_8_TYPE: return static_cast<uint64_t>(static_cast<unsigned char>(dd.value<char>(name)));
    case TypeKind::UINT_16_TYPE: return dd.value<uint16_t>(name);
    case TypeKind::INT_16_TYPE: return static_cast<uint64_t>(dd.value<int16_t>(name));
    case TypeKind::UINT_32_TYPE: return dd.value<uint32_t>(name);
    case TypeKind::INT_32_TYPE: return static_cast<uint64_t>(dd.value<int32_t>(name));
    case TypeKind::UINT_64_TYPE: return dd.value<uint64_t>(name);
    case TypeKind::INT_64_TYPE: return static_cast<uint64_t>(dd.value<int64_t>(name));
    default:
        throw std::invalid_argument("Unsupported unsigned conversion for member: " + name);
    }
}

double read_dds_double(const DynamicData& dd, const std::string& name, TypeKind k)
{
    if (k == TypeKind::FLOAT_64_TYPE) return dd.value<double>(name);
    if (k == TypeKind::FLOAT_32_TYPE) return dd.value<float>(name);
    return static_cast<double>(read_dds_int(dd, name, k));
}

void write_dds_int(DynamicData& dd, const std::string& name, TypeKind k, int64_t val)
{
    switch (k.underlying()) {
    case TypeKind::INT_8_TYPE: dd.value<int8_t>(name, static_cast<int8_t>(val)); break;
    case TypeKind::CHAR_8_TYPE: dd.value<char>(name, static_cast<char>(val)); break;
    case TypeKind::OCTET_TYPE:
    case TypeKind::UINT_8_TYPE: dd.value<uint8_t>(name, static_cast<uint8_t>(val)); break;
    case TypeKind::INT_16_TYPE: dd.value<int16_t>(name, static_cast<int16_t>(val)); break;
    case TypeKind::UINT_16_TYPE: dd.value<uint16_t>(name, static_cast<uint16_t>(val)); break;
    case TypeKind::INT_32_TYPE:
    case TypeKind::ENUMERATION_TYPE: dd.value<int32_t>(name, static_cast<int32_t>(val)); break;
    case TypeKind::UINT_32_TYPE: dd.value<uint32_t>(name, static_cast<uint32_t>(val)); break;
    case TypeKind::INT_64_TYPE: dd.value<int64_t>(name, val); break;
    case TypeKind::UINT_64_TYPE: dd.value<uint64_t>(name, static_cast<uint64_t>(val)); break;
    default:
        throw std::invalid_argument("Unsupported integer target for member: " + name);
    }
}

void write_dds_uint(DynamicData& dd, const std::string& name, TypeKind k, uint64_t val)
{
    write_dds_int(dd, name, k, static_cast<int64_t>(val));
}

void dds_to_pb_message(const DynamicData& dd, Message& msg, google::protobuf::DynamicMessageFactory& factory);
void pb_to_dds_message(const Message& msg, DynamicData& dd);

void set_singular_pb_field(
        const DynamicData& dd,
        const std::string& name,
        const DynamicType& raw_member_type,
        Message& msg,
        const FieldDescriptor* field,
        google::protobuf::DynamicMessageFactory& factory)
{
    const auto* refl = msg.GetReflection();
    const auto& mtype = unwrap_alias(raw_member_type);
    const auto k = mtype.kind();

    switch (field->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        refl->SetInt32(&msg, field, static_cast<int32_t>(read_dds_int(dd, name, k)));
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        refl->SetInt64(&msg, field, read_dds_int(dd, name, k));
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        refl->SetUInt32(&msg, field, static_cast<uint32_t>(read_dds_uint(dd, name, k)));
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        refl->SetUInt64(&msg, field, read_dds_uint(dd, name, k));
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        refl->SetDouble(&msg, field, read_dds_double(dd, name, k));
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        refl->SetFloat(&msg, field, static_cast<float>(read_dds_double(dd, name, k)));
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        refl->SetBool(&msg, field, dd.value<bool>(name));
        break;
    case FieldDescriptor::CPPTYPE_ENUM: {
        const int num = static_cast<int>(read_dds_int(dd, name, k));
        const auto* ev = field->enum_type()->FindValueByNumber(num);
        if (ev != nullptr) {
            refl->SetEnum(&msg, field, ev);
        } else {
            refl->SetEnumValue(&msg, field, num);
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING:
        if (field->type() == FieldDescriptor::TYPE_BYTES && is_byte_collection(mtype)) {
            const auto bytes = read_bytes_from_member(dd, name, mtype);
            refl->SetString(&msg, field, std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        } else {
            refl->SetString(&msg, field, dd.value<std::string>(name));
        }
        break;
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData nested = dd.value<DynamicData>(name);
        Message* sub = refl->MutableMessage(&msg, field, &factory);
        dds_to_pb_message(nested, *sub, factory);
        break;
    }
    }
}

void add_repeated_pb_elements(
        const DynamicData& dd,
        const std::string& name,
        const DynamicType& raw_member_type,
        Message& msg,
        const FieldDescriptor* field,
        google::protobuf::DynamicMessageFactory& factory)
{
    const auto* refl = msg.GetReflection();
    const auto& ctype = static_cast<const CollectionType&>(unwrap_alias(raw_member_type));
    const auto& elem_type = unwrap_alias(ctype.content_type());
    const auto ek = elem_type.kind();

    if (field->is_map()) {
        DynamicData seq = dd.value<DynamicData>(name);
        const uint32_t count = seq.member_count();
        const auto* key_f = field->message_type()->FindFieldByName("key");
        const auto* val_f = field->message_type()->FindFieldByName("value");
        const auto& pair_st = static_cast<const StructType&>(elem_type);
        for (uint32_t i = 1; i <= count; ++i) {
            DynamicData pair_dd = seq.value<DynamicData>(i);
            Message* entry = refl->AddMessage(&msg, field, &factory);
            set_singular_pb_field(pair_dd, "key", pair_st.member("key").type(), *entry, key_f, factory);
            set_singular_pb_field(pair_dd, "value", pair_st.member("value").type(), *entry, val_f, factory);
        }
        return;
    }

    switch (field->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        for (auto v : dd.get_values<int32_t>(name)) refl->AddInt32(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        for (auto v : dd.get_values<int64_t>(name)) refl->AddInt64(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        for (auto v : dd.get_values<uint32_t>(name)) refl->AddUInt32(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        for (auto v : dd.get_values<uint64_t>(name)) refl->AddUInt64(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        for (auto v : dd.get_values<double>(name)) refl->AddDouble(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        for (auto v : dd.get_values<float>(name)) refl->AddFloat(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_BOOL: {
        DynamicData seq = dd.value<DynamicData>(name);
        for (uint32_t i = 1; i <= seq.member_count(); ++i) {
            refl->AddBool(&msg, field, seq.value<bool>(i));
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_ENUM:
        for (auto v : dd.get_values<int32_t>(name)) refl->AddEnumValue(&msg, field, v);
        break;
    case FieldDescriptor::CPPTYPE_STRING: {
        DynamicData seq = dd.value<DynamicData>(name);
        for (uint32_t i = 1; i <= seq.member_count(); ++i) {
            refl->AddString(&msg, field, seq.value<std::string>(i));
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        if (ek != TypeKind::STRUCTURE_TYPE && ek != TypeKind::UNION_TYPE) {
            throw std::invalid_argument("Repeated message field requires struct/union sequence: " + name);
        }
        DynamicData seq = dd.value<DynamicData>(name);
        const uint32_t count = seq.member_count();
        for (uint32_t i = 1; i <= count; ++i) {
            DynamicData elem_dd = seq.value<DynamicData>(i);
            Message* sub = refl->AddMessage(&msg, field, &factory);
            dds_to_pb_message(elem_dd, *sub, factory);
        }
        break;
    }
    }
}

void dds_to_pb_message(
        const DynamicData& dd,
        Message& msg,
        google::protobuf::DynamicMessageFactory& factory)
{
    const auto* desc = msg.GetDescriptor();
    const auto& raw_type = unwrap_alias(dd.type());

    if (raw_type.kind() == TypeKind::UNION_TYPE) {
        const auto& ut = static_cast<const UnionType&>(raw_type);
        const auto disc = dd.get_discriminator();
        const auto idx = ut.find_member_by_label(disc);
        if (idx == UnionType::INVALID_INDEX) {
            return;
        }
        const auto& member = ut.member(idx);
        const std::string mname(member.name().c_str());
        const auto* field = desc->FindFieldByName(mname);
        if (field != nullptr) {
            set_singular_pb_field(dd, mname, member.type(), msg, field, factory);
        }
        return;
    }

    if (raw_type.kind() != TypeKind::STRUCTURE_TYPE) {
        throw std::invalid_argument("DDS sample passed to Protobuf converter must be a struct or union");
    }

    const auto& st = static_cast<const StructType&>(raw_type);
    for (std::size_t i = 0; i < st.member_count(); ++i) {
        const auto& member = st.member(static_cast<uint32_t>(i));
        const std::string mname(member.name().c_str());
        if (!dd.member_exists(mname)) {
            continue;
        }
        const auto& mtype = unwrap_alias(member.type());

        // Support IDL union member matching a proto3 `oneof` block by name
        if (mtype.kind() == TypeKind::UNION_TYPE && desc->FindFieldByName(mname) == nullptr) {
            const auto* oneof = desc->FindOneofByName(mname);
            if (oneof != nullptr) {
                DynamicData union_dd = dd.value<DynamicData>(mname);
                dds_to_pb_message(union_dd, msg, factory);
                continue;
            }
        }

        const auto* field = desc->FindFieldByName(mname);
        if (field == nullptr) {
            continue;
        }
        if (field->is_repeated()) {
            add_repeated_pb_elements(dd, mname, mtype, msg, field, factory);
        } else {
            set_singular_pb_field(dd, mname, mtype, msg, field, factory);
        }
    }
}

void set_singular_dds_member(
        const Message& msg,
        const FieldDescriptor* field,
        DynamicData& dd,
        const std::string& name,
        const DynamicType& raw_member_type)
{
    const auto* refl = msg.GetReflection();
    const auto& mtype = unwrap_alias(raw_member_type);
    const auto k = mtype.kind();

    switch (field->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        write_dds_int(dd, name, k, refl->GetInt32(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        write_dds_int(dd, name, k, refl->GetInt64(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        write_dds_uint(dd, name, k, refl->GetUInt32(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        write_dds_uint(dd, name, k, refl->GetUInt64(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        if (k == TypeKind::FLOAT_32_TYPE) dd.value<float>(name, static_cast<float>(refl->GetDouble(msg, field)));
        else dd.value<double>(name, refl->GetDouble(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        if (k == TypeKind::FLOAT_64_TYPE) dd.value<double>(name, refl->GetFloat(msg, field));
        else dd.value<float>(name, refl->GetFloat(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        dd.value<bool>(name, refl->GetBool(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_ENUM:
        write_dds_int(dd, name, k, refl->GetEnumValue(msg, field));
        break;
    case FieldDescriptor::CPPTYPE_STRING: {
        const std::string val = refl->GetString(msg, field);
        if (is_byte_collection(mtype)) {
            write_bytes_to_member(
                    dd,
                    name,
                    mtype,
                    std::vector<std::uint8_t>(val.begin(), val.end()));
        } else {
            dd.value<std::string>(name, val);
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData nested(mtype);
        pb_to_dds_message(refl->GetMessage(msg, field), nested);
        dd.value<DynamicData>(name, nested);
        break;
    }
    }
}

void set_repeated_dds_member(
        const Message& msg,
        const FieldDescriptor* field,
        DynamicData& dd,
        const std::string& name,
        const DynamicType& raw_member_type)
{
    const auto* refl = msg.GetReflection();
    const int n = refl->FieldSize(msg, field);
    if (n == 0) {
        return;
    }
    const auto& ctype = static_cast<const CollectionType&>(unwrap_alias(raw_member_type));
    const auto& elem_type = unwrap_alias(ctype.content_type());

    if (field->is_map()) {
        DynamicData seq(ctype);
        const auto* key_f = field->message_type()->FindFieldByName("key");
        const auto* val_f = field->message_type()->FindFieldByName("value");
        const auto& pair_st = static_cast<const StructType&>(elem_type);
        for (int i = 0; i < n; ++i) {
            const auto& entry = refl->GetRepeatedMessage(msg, field, i);
            DynamicData pair_dd(elem_type);
            set_singular_dds_member(entry, key_f, pair_dd, "key", pair_st.member("key").type());
            set_singular_dds_member(entry, val_f, pair_dd, "value", pair_st.member("value").type());
            seq.value<DynamicData>(static_cast<uint32_t>(i + 1), pair_dd);
        }
        dd.value<DynamicData>(name, seq);
        return;
    }

    switch (field->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32: {
        std::vector<int32_t> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedInt32(msg, field, i);
        dd.set_values<int32_t>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_INT64: {
        std::vector<int64_t> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedInt64(msg, field, i);
        dd.set_values<int64_t>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_UINT32: {
        std::vector<uint32_t> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedUInt32(msg, field, i);
        dd.set_values<uint32_t>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_UINT64: {
        std::vector<uint64_t> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedUInt64(msg, field, i);
        dd.set_values<uint64_t>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_DOUBLE: {
        std::vector<double> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedDouble(msg, field, i);
        dd.set_values<double>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_FLOAT: {
        std::vector<float> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedFloat(msg, field, i);
        dd.set_values<float>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_BOOL: {
        DynamicData seq(ctype);
        for (int i = 0; i < n; ++i) {
            seq.value<bool>(static_cast<uint32_t>(i + 1), refl->GetRepeatedBool(msg, field, i));
        }
        dd.value<DynamicData>(name, seq);
        break;
    }
    case FieldDescriptor::CPPTYPE_ENUM: {
        std::vector<int32_t> vals(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) vals[static_cast<std::size_t>(i)] = refl->GetRepeatedEnumValue(msg, field, i);
        dd.set_values<int32_t>(name, vals);
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING: {
        DynamicData seq(ctype);
        for (int i = 0; i < n; ++i) {
            seq.value<std::string>(static_cast<uint32_t>(i + 1), refl->GetRepeatedString(msg, field, i));
        }
        dd.value<DynamicData>(name, seq);
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        DynamicData seq(ctype);
        for (int i = 0; i < n; ++i) {
            DynamicData elem_dd(elem_type);
            pb_to_dds_message(refl->GetRepeatedMessage(msg, field, i), elem_dd);
            seq.value<DynamicData>(static_cast<uint32_t>(i + 1), elem_dd);
        }
        dd.value<DynamicData>(name, seq);
        break;
    }
    }
}

void pb_to_dds_message(const Message& msg, DynamicData& dd)
{
    const auto* desc = msg.GetDescriptor();
    const auto* refl = msg.GetReflection();
    const auto& raw_type = unwrap_alias(dd.type());

    if (raw_type.kind() == TypeKind::UNION_TYPE) {
        const auto& ut = static_cast<const UnionType&>(raw_type);
        for (std::size_t i = 0; i < ut.member_count(); ++i) {
            const auto& member = ut.member(static_cast<uint32_t>(i));
            const std::string mname(member.name().c_str());
            const auto* field = desc->FindFieldByName(mname);
            if (field != nullptr && !field->is_repeated() && refl->HasField(msg, field)) {
                set_singular_dds_member(msg, field, dd, mname, member.type());
                return;
            }
        }
        return;
    }

    if (raw_type.kind() != TypeKind::STRUCTURE_TYPE) {
        throw std::invalid_argument("Target DDS DynamicData must be a struct or union");
    }

    const auto& st = static_cast<const StructType&>(raw_type);
    for (std::size_t i = 0; i < st.member_count(); ++i) {
        const auto& member = st.member(static_cast<uint32_t>(i));
        const std::string mname(member.name().c_str());
        const auto& mtype = unwrap_alias(member.type());

        if (mtype.kind() == TypeKind::UNION_TYPE && desc->FindFieldByName(mname) == nullptr) {
            const auto* oneof = desc->FindOneofByName(mname);
            if (oneof != nullptr && refl->HasOneof(msg, oneof)) {
                DynamicData union_dd(mtype);
                pb_to_dds_message(msg, union_dd);
                dd.value<DynamicData>(mname, union_dd);
                continue;
            }
        }

        const auto* field = desc->FindFieldByName(mname);
        if (field == nullptr) {
            continue;
        }
        if (field->is_repeated()) {
            set_repeated_dds_member(msg, field, dd, mname, mtype);
        } else if (field->has_presence()) {
            if (refl->HasField(msg, field)) {
                set_singular_dds_member(msg, field, dd, mname, mtype);
            }
        } else {
            // Implicit presence in proto3: always copy scalar value (0/""/false if unset, or set value)
            set_singular_dds_member(msg, field, dd, mname, mtype);
        }
    }
}

} // namespace

ProtobufDynamicDataConverter::ProtobufDynamicDataConverter(
        const std::string& descriptor_file,
        const std::string& message_type,
        WireFormat wire_format)
{
    std::ifstream input(descriptor_file, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot open Protobuf descriptor_file: " + descriptor_file);
    }
    google::protobuf::FileDescriptorSet set;
    if (!set.ParseFromIstream(&input)) {
        throw std::runtime_error("Invalid FileDescriptorSet in: " + descriptor_file);
    }
    initialize_from_set(set, message_type, wire_format);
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
    pool_ = std::make_shared<google::protobuf::DescriptorPool>();
    for (const auto& file_proto : descriptor_set.file()) {
        if (pool_->FindFileByName(file_proto.name()) != nullptr) {
            continue;
        }
        if (pool_->BuildFile(file_proto) == nullptr) {
            throw std::runtime_error(
                    "Failed to build Protobuf descriptor for file: " + file_proto.name());
        }
    }
    message_type_ = message_type;
    if (!message_type_.empty() && message_type_.front() == '.') {
        message_type_.erase(0, 1);
    }
    descriptor_ = pool_->FindMessageTypeByName(message_type_);
    if (descriptor_ == nullptr) {
        throw std::runtime_error(
                "Protobuf message type '" + message_type_ + "' not found in descriptor set");
    }
    factory_ = std::make_shared<google::protobuf::DynamicMessageFactory>(pool_.get());
    wire_format_ = wire_format;
}

std::string ProtobufDynamicDataConverter::derive_protobuf_type_name(
        const std::string& dds_type_name)
{
    std::string result;
    result.reserve(dds_type_name.size());
    for (std::size_t i = 0; i < dds_type_name.size(); ++i) {
        if (i + 1 < dds_type_name.size() &&
            dds_type_name[i] == ':' &&
            dds_type_name[i + 1] == ':') {
            if (!result.empty()) {
                result += '.';
            }
            ++i;
        } else {
            result += dds_type_name[i];
        }
    }
    return result;
}

std::vector<std::uint8_t> ProtobufDynamicDataConverter::serialize(
        const DynamicData& dds_sample) const
{
    std::unique_ptr<Message> message(factory_->GetPrototype(descriptor_)->New());
    dds_to_pb_message(dds_sample, *message, *factory_);

    std::string encoded;
    if (wire_format_ == WireFormat::Json) {
        google::protobuf::util::JsonPrintOptions options;
        options.preserve_proto_field_names = false;
        const auto status = google::protobuf::util::MessageToJsonString(*message, &encoded, options);
        if (!status.ok()) {
            throw std::runtime_error("Protobuf JSON serialization failed: " + std::string(status.message()));
        }
    } else {
        if (!message->SerializeToString(&encoded)) {
            throw std::runtime_error("Protobuf binary serialization failed for " + message_type_);
        }
    }
    return std::vector<std::uint8_t>(encoded.begin(), encoded.end());
}

void ProtobufDynamicDataConverter::deserialize(
        const std::uint8_t* bytes,
        std::size_t size,
        DynamicData& dds_sample) const
{
    std::unique_ptr<Message> message(factory_->GetPrototype(descriptor_)->New());
    if (wire_format_ == WireFormat::Json) {
        google::protobuf::util::JsonParseOptions options;
        options.ignore_unknown_fields = true;
        const std::string text(reinterpret_cast<const char*>(bytes), size);
        const auto status = google::protobuf::util::JsonStringToMessage(text, message.get(), options);
        if (!status.ok()) {
            throw std::runtime_error(
                    "Protobuf JSON deserialization failed: " + std::string(status.message()));
        }
    } else {
        if (!message->ParseFromArray(bytes, static_cast<int>(size))) {
            throw std::runtime_error("Protobuf binary deserialization failed for " + message_type_);
        }
    }
    dds_sample.clear_all_members();
    pb_to_dds_message(*message, dds_sample);
}

std::vector<std::uint8_t> ProtobufDynamicDataConverter::read_buffer_member(
        const DynamicData& container,
        const std::string& buffer_member)
{
    const auto parts = split_member_path(buffer_member);
    const auto& leaf_type = resolve_member_type(container.type(), parts);
    if (parts.size() == 1) {
        return read_bytes_from_member(container, parts[0], leaf_type);
    }
    DynamicData current = container.value<DynamicData>(parts[0]);
    for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
        current = current.value<DynamicData>(parts[i]);
    }
    return read_bytes_from_member(current, parts.back(), leaf_type);
}

void ProtobufDynamicDataConverter::write_buffer_member(
        DynamicData& container,
        const std::string& buffer_member,
        const std::vector<std::uint8_t>& bytes)
{
    const auto parts = split_member_path(buffer_member);
    const auto& leaf_type = resolve_member_type(container.type(), parts);
    if (parts.size() == 1) {
        write_bytes_to_member(container, parts[0], leaf_type, bytes);
        return;
    }

    auto loan = container.loan_value(parts[0]);
    std::vector<rti::core::xtypes::LoanedDynamicData> nested_loans;
    nested_loans.reserve(parts.size() - 2);
    rti::core::xtypes::LoanedDynamicData* active = &loan;
    for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
        nested_loans.push_back(active->get().loan_value(parts[i]));
        active = &nested_loans.back();
    }
    write_bytes_to_member(active->get(), parts.back(), leaf_type, bytes);
}

} // namespace rti::gateway::protobuf
