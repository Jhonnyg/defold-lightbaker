// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#define DLIB_LOG_DOMAIN "Lightbaker"

#include "res_probevolume.h"
#include "runtime_ddf_compat.h"

#include <dmsdk/gameobject/component.h>

#include <dmsdk/dlib/math.h>
#include <math.h>
#include <stdint.h>

namespace dmLightbaker
{
    static const uint32_t PROBE_VOLUME_FORMAT_VERSION = 1;
    static const uint32_t PROBE_BRICK_FORMAT_VERSION = 1;
    static const uint32_t MAX_COEFFICIENT_COUNT = 27;
    static const float Y00 = 0.28209479177387814f;

    static const RuntimeDDFScalarField PROBE_BRICK_SCALARS[] = {
        { 9, RUNTIME_DDF_FIXED32 },
        { 10, RUNTIME_DDF_FIXED32 },
        { 11, RUNTIME_DDF_VARINT },
        { 12, RUNTIME_DDF_VARINT },
        { 13, RUNTIME_DDF_FIXED32 },
    };
    static const RuntimeDDFSchema PROBE_BRICK_WIRE_SCHEMA = {
        PROBE_BRICK_SCALARS,
        sizeof(PROBE_BRICK_SCALARS) / sizeof(PROBE_BRICK_SCALARS[0]),
        0,
        0,
    };
    static const RuntimeDDFScalarField PROBE_VOLUME_SCALARS[] = {
        { 3, RUNTIME_DDF_FIXED32 },
        { 4, RUNTIME_DDF_FIXED32 },
        { 8, RUNTIME_DDF_FIXED32 },
        { 9, RUNTIME_DDF_FIXED32 },
        { 14, RUNTIME_DDF_FIXED32 },
    };
    static const RuntimeDDFSchema PROBE_VOLUME_WIRE_SCHEMA = {
        PROBE_VOLUME_SCALARS,
        sizeof(PROBE_VOLUME_SCALARS) / sizeof(PROBE_VOLUME_SCALARS[0]),
        0,
        0,
    };

    template <typename T>
    static dmDDF::Result LoadProbeRuntimeMessage(
        const void* buffer,
        uint32_t buffer_size,
        const RuntimeDDFSchema* schema,
        T** message)
    {
        return LoadRuntimeDDF(
            buffer,
            buffer_size,
            T::m_DDFDescriptor,
            schema,
            (void**) message);
    }

    static bool IsUsable(uint32_t validity)
    {
        return validity == (uint32_t) dmLightbakerDDF::PROBE_VALIDITY_VALID ||
               validity == (uint32_t) dmLightbakerDDF::PROBE_VALIDITY_RELOCATED ||
               validity == (uint32_t) dmLightbakerDDF::PROBE_VALIDITY_REPAIRED;
    }

    static uint32_t CoefficientsPerChannel(uint32_t sh_order)
    {
        return (sh_order + 1u) * (sh_order + 1u);
    }

    static uint32_t CoefficientCount(uint32_t sh_order)
    {
        return 3u * CoefficientsPerChannel(sh_order);
    }

    static bool IsSupportedFormat(uint32_t sh_order, uint32_t format)
    {
        return (sh_order == 1 && format ==
                dmLightbakerDDF::PROBE_COEFFICIENT_FORMAT_FLOAT32_L1) ||
               (sh_order == 2 && format ==
                dmLightbakerDDF::PROBE_COEFFICIENT_FORMAT_FLOAT32_L2);
    }

    // Match the authoring limit. Check before multiplying all three dimensions
    // so even malformed 32-bit dimensions cannot overflow the count.
    static bool IsValidGrid(uint32_t x, uint32_t y, uint32_t z)
    {
        const uint32_t MAX_PROBES = 1000000;
        return x && y && z && (uint64_t)x * y <= MAX_PROBES / z;
    }

    static bool ValidateBrick(const dmLightbakerDDF::ProbeBrick* brick)
    {
        if (!brick ||
            brick->m_FormatVersion != PROBE_BRICK_FORMAT_VERSION ||
            !IsValidGrid(brick->m_GridX, brick->m_GridY, brick->m_GridZ) ||
            !IsSupportedFormat(brick->m_ShOrder, brick->m_CoefficientFormat))
        {
            return false;
        }

        const uint64_t count = brick->m_GridX * brick->m_GridY * brick->m_GridZ;
        const uint32_t side = brick->m_VisibilityResolution;
        return (side == 0 || side == 16 || side == 32) &&
               brick->m_VisibilityDepth.m_Count == count * 12u * side * side &&
               brick->m_ShCoefficients.m_Count == count * CoefficientCount(brick->m_ShOrder) &&
               brick->m_RelocationOffsets.m_Count == count * 3u &&
               brick->m_Validity.m_Count == count;
    }

    template <typename T>
    static bool IsIdentity(const T& transform)
    {
        if (transform.m_Count != 16)
        {
            return false;
        }

        for (uint32_t index = 0; index < 16; ++index)
        {
            const float expected = index % 5 == 0 ? 1.0f : 0.0f;
            if (fabsf(transform[index] - expected) > 1.0e-6f)
            {
                return false;
            }
        }

        return true;
    }

    bool ValidateProbeVolume(const ProbeVolumeResource* resource)
    {
        const dmLightbakerDDF::ProbeVolume* volume = resource->m_DDF;
        if (!volume || volume->m_FormatVersion != PROBE_VOLUME_FORMAT_VERSION ||
            volume->m_BoundsMin.m_Count != 3 ||
            volume->m_BoundsMax.m_Count != 3 ||
            volume->m_Spacing.m_Count != 3 ||
            volume->m_FallbackIrradiance.m_Count != 3 ||
            !IsIdentity(volume->m_VolumeTransform) ||
            !IsValidGrid(volume->m_GridX, volume->m_GridY, volume->m_GridZ) ||
            volume->m_BrickDepth == 0 ||
            !IsSupportedFormat(volume->m_ShOrder, volume->m_CoefficientFormat) ||
            volume->m_Bricks.m_Count != resource->m_Bricks.Size())
        {
            return false;
        }

        const uint32_t size = volume->m_SunShadowResolution;
        if (size != 0)
        {
            if (size < 128 || size > 2048 || (size & (size - 1)) != 0 ||
                !resource->m_SunTexture || volume->m_SunProjection.m_Count != 12 ||
                volume->m_SunRadiance.m_Count != 3)
                return false;
            for (uint32_t i = 0; i < 12; ++i)
            {
                if (!isfinite(volume->m_SunProjection[i]))
                    return false;
            }
            for (uint32_t i = 0; i < 3; ++i)
            {
                if (!isfinite(volume->m_SunRadiance[i]) || volume->m_SunRadiance[i] < 0)
                    return false;
            }
        }

        uint32_t expected_start_z = 0;
        for (uint32_t index = 0; index < volume->m_Bricks.m_Count; ++index)
        {
            const dmLightbakerDDF::ProbeBrickRef& reference = volume->m_Bricks[index];
            const ProbeBrickResource* brick_resource = resource->m_Bricks[index];
            if (!brick_resource || !ValidateBrick(brick_resource->m_DDF))
            {
                return false;
            }

            const dmLightbakerDDF::ProbeBrick* brick = brick_resource->m_DDF;
            if (reference.m_BrickIndex != index || brick->m_BrickIndex != index ||
                reference.m_StartZ != expected_start_z ||
                brick->m_StartZ != expected_start_z ||
                reference.m_GridZ != brick->m_GridZ ||
                // BrickForZ selects a brick by dividing Z by the declared depth.
                brick->m_GridZ != dmMath::Min(volume->m_BrickDepth, volume->m_GridZ - expected_start_z) ||
                brick->m_GridX != volume->m_GridX ||
                brick->m_GridY != volume->m_GridY ||
                brick->m_ShOrder != volume->m_ShOrder ||
                brick->m_VisibilityResolution != resource->m_Bricks[0]->m_DDF->m_VisibilityResolution ||
                brick->m_CoefficientFormat != volume->m_CoefficientFormat)
            {
                return false;
            }

            expected_start_z += reference.m_GridZ;
        }

        return expected_start_z == volume->m_GridZ;
    }

    static dmResource::Result BrickPreload(
        const dmResource::ResourcePreloadParams* params)
    {
        dmLightbakerDDF::ProbeBrick* ddf = 0;
        if (LoadProbeRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &PROBE_BRICK_WIRE_SCHEMA,
                &ddf) != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        if (!ValidateBrick(ddf))
        {
            dmDDF::FreeMessage(ddf);
            return dmResource::RESULT_FORMAT_ERROR;
        }

        *params->m_PreloadData = ddf;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result BrickCreate(
        const dmResource::ResourceCreateParams* params)
    {
        ProbeBrickResource* resource = new ProbeBrickResource();
        resource->m_DDF = (dmLightbakerDDF::ProbeBrick*) params->m_PreloadData;
        dmResource::SetResource(params->m_Resource, resource);
        dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        return dmResource::RESULT_OK;
    }

    static dmResource::Result BrickDestroy(
        const dmResource::ResourceDestroyParams* params)
    {
        ProbeBrickResource* resource =
            (ProbeBrickResource*) dmResource::GetResource(params->m_Resource);
        dmDDF::FreeMessage(resource->m_DDF);
        delete resource;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result BrickRecreate(
        const dmResource::ResourceRecreateParams* params)
    {
        dmLightbakerDDF::ProbeBrick* replacement = 0;
        if (LoadProbeRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &PROBE_BRICK_WIRE_SCHEMA,
                &replacement) !=
            dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        if (!ValidateBrick(replacement))
        {
            dmDDF::FreeMessage(replacement);
            return dmResource::RESULT_FORMAT_ERROR;
        }

        ProbeBrickResource* resource =
            (ProbeBrickResource*) dmResource::GetResource(params->m_Resource);
        dmDDF::FreeMessage(resource->m_DDF);
        resource->m_DDF = replacement;
        dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        return dmResource::RESULT_OK;
    }

    static ResourceResult RegisterBrick(HResourceTypeContext context, HResourceType type)
    {
        return (ResourceResult) dmResource::SetupType(
            context, type, 0, BrickPreload, BrickCreate, 0,
            BrickDestroy, BrickRecreate);
    }

    static void ReleaseVolume(dmResource::HFactory factory, ProbeVolumeResource* resource)
    {
        for (uint32_t index = 0; index < resource->m_Bricks.Size(); ++index)
        {
            if (resource->m_Bricks[index])
            {
                dmResource::Release(factory, resource->m_Bricks[index]);
            }
        }

        resource->m_Bricks.SetSize(0);
        if (resource->m_SunTexture)
        {
            dmResource::Release(factory, resource->m_SunTexture);
            resource->m_SunTexture = 0;
        }
        if (resource->m_DDF)
        {
            dmDDF::FreeMessage(resource->m_DDF);
        }

        resource->m_DDF = 0;
    }

    static dmResource::Result AcquireVolume(
        dmResource::HFactory factory,
        ProbeVolumeResource* resource)
    {
        if (resource->m_DDF->m_SunShadowResolution)
        {
            const char* texture = resource->m_DDF->m_SunShadowTexture;
            if (!texture || !texture[0])
                return dmResource::RESULT_FORMAT_ERROR;
            dmResource::Result result = dmResource::Get(factory, texture, &resource->m_SunTexture);
            if (result != dmResource::RESULT_OK)
                return result;
        }

        resource->m_Bricks.SetCapacity(resource->m_DDF->m_Bricks.m_Count);
        for (uint32_t index = 0; index < resource->m_DDF->m_Bricks.m_Count; ++index)
        {
            ProbeBrickResource* brick = 0;
            dmResource::Result result = dmResource::Get(
                factory,
                resource->m_DDF->m_Bricks[index].m_ResourcePath,
                (void**) &brick);
            if (result != dmResource::RESULT_OK)
            {
                return result;
            }

            resource->m_Bricks.Push(brick);
        }

        return ValidateProbeVolume(resource)
                ? dmResource::RESULT_OK : dmResource::RESULT_FORMAT_ERROR;
    }

    static dmResource::Result VolumePreload(
        const dmResource::ResourcePreloadParams* params)
    {
        dmLightbakerDDF::ProbeVolume* ddf = 0;
        if (LoadProbeRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &PROBE_VOLUME_WIRE_SCHEMA,
                &ddf) != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        if (ddf->m_SunShadowResolution && ddf->m_SunShadowTexture && ddf->m_SunShadowTexture[0])
            dmResource::PreloadHint(params->m_HintInfo, ddf->m_SunShadowTexture);

        for (uint32_t index = 0; index < ddf->m_Bricks.m_Count; ++index)
        {
            dmResource::PreloadHint(params->m_HintInfo, ddf->m_Bricks[index].m_ResourcePath);
        }

        *params->m_PreloadData = ddf;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result VolumeCreate(
        const dmResource::ResourceCreateParams* params)
    {
        ProbeVolumeResource* resource = new ProbeVolumeResource();
        resource->m_DDF = (dmLightbakerDDF::ProbeVolume*) params->m_PreloadData;
        dmResource::Result result = AcquireVolume(params->m_Factory, resource);
        if (result == dmResource::RESULT_OK)
        {
            dmResource::SetResource(params->m_Resource, resource);
            dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        }
        else
        {
            ReleaseVolume(params->m_Factory, resource);
            delete resource;
        }

        return result;
    }

    static dmResource::Result VolumeDestroy(
        const dmResource::ResourceDestroyParams* params)
    {
        ProbeVolumeResource* resource =
            (ProbeVolumeResource*) dmResource::GetResource(params->m_Resource);
        ReleaseVolume(params->m_Factory, resource);
        delete resource;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result VolumeRecreate(
        const dmResource::ResourceRecreateParams* params)
    {
        dmLightbakerDDF::ProbeVolume* ddf = 0;
        if (LoadProbeRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &PROBE_VOLUME_WIRE_SCHEMA,
                &ddf) != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        ProbeVolumeResource replacement;
        replacement.m_DDF = ddf;
        dmResource::Result result = AcquireVolume(params->m_Factory, &replacement);
        if (result != dmResource::RESULT_OK)
        {
            ReleaseVolume(params->m_Factory, &replacement);
            return result;
        }

        ProbeVolumeResource* resource =
            (ProbeVolumeResource*) dmResource::GetResource(params->m_Resource);
        ReleaseVolume(params->m_Factory, resource);
        resource->m_DDF = replacement.m_DDF;
        resource->m_Bricks.Swap(replacement.m_Bricks);
        resource->m_SunTexture = replacement.m_SunTexture;
        replacement.m_SunTexture = 0;
        replacement.m_DDF = 0;
        dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        return dmResource::RESULT_OK;
    }

    static ResourceResult RegisterVolume(HResourceTypeContext context, HResourceType type)
    {
        return (ResourceResult) dmResource::SetupType(
            context, type, 0, VolumePreload, VolumeCreate, 0,
            VolumeDestroy, VolumeRecreate);
    }

    static void AxisWeights(
        float value,
        float minimum,
        float spacing,
        uint32_t count,
        uint32_t indices[2],
        float weights[2])
    {
        if (count == 1 || spacing <= 0.0f)
        {
            indices[0] = indices[1] = 0;
            weights[0] = 1.0f;
            weights[1] = 0.0f;
            return;
        }

        const float coordinate = dmMath::Clamp((value - minimum) / spacing, 0.0f, (float)count - 1.0f);
        uint32_t lower = (uint32_t) floorf(coordinate);
        if (lower >= count - 1)
        {
            lower = count - 2;
        }

        const float fraction = coordinate - lower;
        indices[0] = lower;
        indices[1] = lower + 1;
        weights[0] = 1.0f - fraction;
        weights[1] = fraction;
    }

    static const dmLightbakerDDF::ProbeBrick* BrickForZ(
        const ProbeVolumeResource* resource,
        uint32_t z,
        uint32_t* local_z)
    {
        const uint32_t brick_index = dmMath::Min(
            z / resource->m_DDF->m_BrickDepth,
            resource->m_Bricks.Size() - 1u);
        const dmLightbakerDDF::ProbeBrick* brick =
            resource->m_Bricks[brick_index]->m_DDF;
        *local_z = z - brick->m_StartZ;
        return brick;
    }

    static void SetFallback(
        const dmLightbakerDDF::ProbeVolume* volume,
        ProbeInterpolation* result)
    {
        result->m_ShOrder = volume->m_ShOrder;
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            result->m_SH[channel] = dmVMath::Vector4(
                volume->m_FallbackIrradiance[channel] / Y00,
                0.0f, 0.0f, 0.0f) * volume->m_Intensity;
        }

        result->m_Fallback = true;
    }

    static bool SampleProbeVolumeValidated(
        const ProbeVolumeResource* resource,
        const dmVMath::Vector3& world_position,
        ProbeInterpolation* result)
    {
        *result = ProbeInterpolation();
        const dmLightbakerDDF::ProbeVolume* volume = resource->m_DDF;
        dmVMath::Vector3 position = world_position;
        bool inside = true;
        for (uint32_t axis = 0; axis < 3; ++axis)
        {
            const float value = position.getElem(axis);
            if (value < volume->m_BoundsMin[axis] || value > volume->m_BoundsMax[axis])
            {
                inside = false;
            }
        }

        result->m_Inside = inside;
        if (!inside && volume->m_OutsideVolumeMode ==
            dmLightbakerDDF::PROBE_OUTSIDE_VOLUME_MODE_FALLBACK)
        {
            SetFallback(volume, result);
            return true;
        }

        if (!inside)
        {
            for (uint32_t axis = 0; axis < 3; ++axis)
            {
                position.setElem(axis, dmMath::Clamp(position.getElem(axis), volume->m_BoundsMin[axis], volume->m_BoundsMax[axis]));
            }
        }

        uint32_t indices[3][2];
        float weights[3][2];
        const uint32_t counts[3] = { volume->m_GridX, volume->m_GridY, volume->m_GridZ };
        for (uint32_t axis = 0; axis < 3; ++axis)
        {
            AxisWeights(position.getElem(axis), volume->m_BoundsMin[axis],
                        volume->m_Spacing[axis], counts[axis], indices[axis], weights[axis]);
        }

        float total_weight = 0.0f;
        const uint32_t coefficient_count = CoefficientCount(volume->m_ShOrder);
        const uint32_t channel_width = CoefficientsPerChannel(volume->m_ShOrder);
        float coefficients[MAX_COEFFICIENT_COUNT] = {};
        for (uint32_t iz = 0; iz < 2; ++iz)
        {
            for (uint32_t iy = 0; iy < 2; ++iy)
            {
                for (uint32_t ix = 0; ix < 2; ++ix)
                {
                    uint32_t local_z = 0;
                    const dmLightbakerDDF::ProbeBrick* brick = BrickForZ(
                        resource, indices[2][iz], &local_z);
                    const uint32_t local_index = (local_z * volume->m_GridY +
                                                  indices[1][iy]) * volume->m_GridX + indices[0][ix];
                    if (!IsUsable(brick->m_Validity[local_index]))
                    {
                        continue;
                    }

                    const uint32_t corner[3] = {
                        indices[0][ix], indices[1][iy], indices[2][iz]
                    };
                    float weight = 1.0f;
                    for (uint32_t axis = 0; axis < 3; ++axis)
                    {
                        if (counts[axis] == 1 || volume->m_Spacing[axis] <= 0.0f)
                        {
                            continue;
                        }

                        const float nominal = volume->m_BoundsMin[axis] +
                                              corner[axis] * volume->m_Spacing[axis];
                        const float relocated = nominal +
                                                brick->m_RelocationOffsets[local_index * 3u + axis];
                        const float distance = fabsf(
                            position.getElem(axis) - relocated);
                        weight *= dmMath::Max(0.0f,
                                              1.0f - distance / volume->m_Spacing[axis]);
                    }

                    if (weight <= 0.0f)
                    {
                        continue;
                    }

                    for (uint32_t coefficient = 0;
                         coefficient < coefficient_count;
                         ++coefficient)
                    {
                        coefficients[coefficient] +=
                            brick->m_ShCoefficients[local_index *
                                                    coefficient_count + coefficient] * weight;
                    }

                    total_weight += weight;
                }
            }
        }

        if (total_weight <= 1.0e-8f)
        {
            SetFallback(volume, result);
            return true;
        }

        const float scale = volume->m_Intensity / total_weight;
        result->m_ShOrder = volume->m_ShOrder;
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            const uint32_t offset = channel * channel_width;
            result->m_SH[channel] = dmVMath::Vector4(
                coefficients[offset], coefficients[offset + 1],
                coefficients[offset + 2], coefficients[offset + 3]) * scale;
            if (volume->m_ShOrder == 2)
            {
                result->m_SHL2[channel] = dmVMath::Vector4(
                    coefficients[offset + 4], coefficients[offset + 5],
                    coefficients[offset + 6], coefficients[offset + 7]) * scale;
                result->m_SHL2Last.setElem(
                    channel, coefficients[offset + 8] * scale);
            }
        }

        return true;
    }

    bool SampleProbeVolume(
        const ProbeVolumeResource* resource,
        const dmVMath::Vector3& world_position,
        ProbeInterpolation* result)
    {
        return resource && ValidateProbeVolume(resource) &&
               SampleProbeVolumeValidated(resource, world_position, result);
    }

    static void DestroyProbeTextureBuffers(dmBuffer::HBuffer buffers[7])
    {
        for (uint32_t channel = 0; channel < 7; ++channel)
        {
            if (buffers[channel])
            {
                dmBuffer::Destroy(buffers[channel]);
            }

            buffers[channel] = 0;
        }
    }

    bool BuildProbeVolumeTextureBuffers(
        const ProbeVolumeResource* resource,
        dmBuffer::HBuffer buffers[7],
        uint32_t* buffer_count)
    {
        for (uint32_t index = 0; index < 7; ++index)
        {
            buffers[index] = 0;
        }

        *buffer_count = 0;
        if (!resource || !ValidateProbeVolume(resource))
        {
            return false;
        }

        const dmLightbakerDDF::ProbeVolume* volume = resource->m_DDF;
        const uint32_t probe_count = volume->m_GridX * volume->m_GridY * volume->m_GridZ;
        const dmBuffer::StreamDeclaration declaration = {
            dmHashString64("rgba"), dmBuffer::VALUE_TYPE_FLOAT32, 4
        };
        const uint32_t texture_count = volume->m_ShOrder == 2 ? 7u : 3u;
        float* streams[7] = {};
        uint32_t strides[7] = {};
        for (uint32_t channel = 0; channel < texture_count; ++channel)
        {
            if (dmBuffer::Create(probe_count, &declaration, 1,
                                 &buffers[channel]) != dmBuffer::RESULT_OK)
            {
                DestroyProbeTextureBuffers(buffers);
                return false;
            }

            uint32_t count = 0;
            uint32_t components = 0;
            if (dmBuffer::GetStream(buffers[channel], declaration.m_Name,
                                    (void**) &streams[channel], &count, &components,
                                    &strides[channel]) != dmBuffer::RESULT_OK ||
                count != probe_count || components != 4)
            {
                DestroyProbeTextureBuffers(buffers);
                return false;
            }
        }

        uint32_t probe_index = 0;
        for (uint32_t z = 0; z < volume->m_GridZ; ++z)
        {
            for (uint32_t y = 0; y < volume->m_GridY; ++y)
            {
                for (uint32_t x = 0; x < volume->m_GridX; ++x, ++probe_index)
                {
                    const dmVMath::Vector3 position(
                        volume->m_BoundsMin[0] + x * volume->m_Spacing[0],
                        volume->m_BoundsMin[1] + y * volume->m_Spacing[1],
                        volume->m_BoundsMin[2] + z * volume->m_Spacing[2]);
                    ProbeInterpolation sample;
                    if (!SampleProbeVolumeValidated(resource, position, &sample))
                    {
                        DestroyProbeTextureBuffers(buffers);
                        return false;
                    }

                    for (uint32_t channel = 0; channel < 3; ++channel)
                    {
                        // GetStream reports stride in values of the stream's
                        // element type (floats here), not in bytes. Advancing
                        // a byte pointer by this value overlaps consecutive
                        // texels and leaves most of the 3D texture zeroed.
                        float* destination = streams[channel] +
                                             probe_index * strides[channel];
                        for (uint32_t coefficient = 0; coefficient < 4; ++coefficient)
                        {
                            destination[coefficient] =
                                sample.m_SH[channel].getElem(coefficient);
                        }
                    }

                    if (volume->m_ShOrder == 2)
                    {
                        for (uint32_t channel = 0; channel < 3; ++channel)
                        {
                            float* destination = streams[channel + 3] +
                                                 probe_index * strides[channel + 3];
                            for (uint32_t coefficient = 0; coefficient < 4; ++coefficient)
                            {
                                destination[coefficient] =
                                    sample.m_SHL2[channel].getElem(coefficient);
                            }
                        }

                        float* destination = streams[6] + probe_index * strides[6];
                        destination[0] = sample.m_SHL2Last.getX();
                        destination[1] = sample.m_SHL2Last.getY();
                        destination[2] = sample.m_SHL2Last.getZ();
                        destination[3] = 0.0f;
                    }
                }
            }
        }

        *buffer_count = texture_count;
        return true;
    }

    static dmGameObject::CreateResult ProbeVolumeComponentCreate(
        const dmGameObject::ComponentCreateParams& params)
    {
        (void) params;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static dmGameObject::CreateResult ProbeVolumeComponentDestroy(
        const dmGameObject::ComponentDestroyParams& params)
    {
        (void) params;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static dmGameObject::Result RegisterProbeVolumeComponent(
        const dmGameObject::ComponentTypeCreateCtx* context,
        dmGameObject::HComponentType type)
    {
        (void) context;
        dmGameObject::ComponentTypeSetCreateFn(type, ProbeVolumeComponentCreate);
        dmGameObject::ComponentTypeSetDestroyFn(type, ProbeVolumeComponentDestroy);
        return dmGameObject::RESULT_OK;
    }

}

DM_DECLARE_RESOURCE_TYPE(
    ResourceTypeProbeBrickExt,
    "probebrickc",
    dmLightbaker::RegisterBrick,
    0);

DM_DECLARE_RESOURCE_TYPE(
    ResourceTypeProbeVolumeExt,
    "probevolumec",
    dmLightbaker::RegisterVolume,
    0);

// A volume may be attached as a data-only game-object component. This makes
// its compiled resource and brick references reachable from the normal Defold
// collection build graph; sampling remains explicit through the Lua API.
DM_DECLARE_COMPONENT_TYPE(
    ComponentTypeProbeVolumeExt,
    "probevolumec",
    dmLightbaker::RegisterProbeVolumeComponent,
    0);
