#ifndef GIR_ACCESS_PRIVATE_H
#define GIR_ACCESS_PRIVATE_H

#include "gir/gir_access.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"

GIR_BOOL gir_access_reads(GirAccess access);
GIR_BOOL gir_access_writes(GirAccess access);

GirAccess gir_access_sampled_by(GirShaderStage stages);
GirAccess gir_access_shader_read_by(GirShaderStage stages);
GirAccess gir_access_shader_write_by(GirShaderStage stages);
GirAccess gir_access_uniform_by(GirShaderStage stages);
GirAccess gir_access_acceleration_structure_read_by(GirShaderStage stages);
GirAccess gir_descriptor_access(GirDescriptorUsage usage, GirShaderStage stages);

#endif
