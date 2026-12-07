#pragma once

/**
 * @file ProtobufTransformationPlugin.hpp
 * @brief C entry point for the RTI Routing Service Protobuf v3 Transformation Plugin.
 */

#include <rti/routing/transf/TransformationPlugin.hpp>

/**
 * @brief Entry point registered under `<transformation_plugin><create_function>`
 *        in an RTI Routing Service XML configuration file.
 */
extern "C" RTI_USER_DLL_EXPORT
struct RTI_RoutingServiceTransformationPlugin*
RTI_TSFM_ProtobufTransformationPlugin_create(
        const struct RTI_RoutingServiceProperties* properties,
        RTI_RoutingServiceEnvironment* environment);
