#pragma once

#include <rti/routing/transf/TransformationPlugin.hpp>

extern "C" RTI_USER_DLL_EXPORT
struct RTI_RoutingServiceTransformationPlugin*
RTI_TSFM_ProtobufTransformationPlugin_create(
        const struct RTI_RoutingServiceProperties* properties,
        RTI_RoutingServiceEnvironment* env);
