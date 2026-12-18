#ifndef GIR_ACCESS_H
#define GIR_ACCESS_H

#include "gir/gir_common.h"

GIR_EXTERN_C_BEGIN

typedef u64 GirAccess;

#define GIR_ACCESS_EMPTY               ((GirAccess)0)
#define GIR_ACCESS_NONE                ((GirAccess)1 << 0)
#define GIR_ACCESS_COLOR_READ          ((GirAccess)1 << 1)
#define GIR_ACCESS_COLOR_WRITE         ((GirAccess)1 << 2)
#define GIR_ACCESS_COLOR_RW            (GIR_ACCESS_COLOR_READ | GIR_ACCESS_COLOR_WRITE)
#define GIR_ACCESS_DEPTH_STENCIL_READ  ((GirAccess)1 << 3)
#define GIR_ACCESS_DEPTH_STENCIL_WRITE ((GirAccess)1 << 4)
#define GIR_ACCESS_DEPTH_STENCIL_RW (GIR_ACCESS_DEPTH_STENCIL_READ | GIR_ACCESS_DEPTH_STENCIL_WRITE)
#define GIR_ACCESS_VERTEX_SAMPLED   ((GirAccess)1 << 5)
#define GIR_ACCESS_VERTEX_READ      ((GirAccess)1 << 6)
#define GIR_ACCESS_ATTRIBUTE_READ   ((GirAccess)1 << 7)
#define GIR_ACCESS_INDEX_READ       ((GirAccess)1 << 8)
#define GIR_ACCESS_INDIRECT_READ    ((GirAccess)1 << 9)
#define GIR_ACCESS_VERTEX_UNIFORM_READ   ((GirAccess)1 << 10)
#define GIR_ACCESS_FRAGMENT_SAMPLED      ((GirAccess)1 << 11)
#define GIR_ACCESS_FRAGMENT_READ         ((GirAccess)1 << 12)
#define GIR_ACCESS_FRAGMENT_WRITE        ((GirAccess)1 << 13)
#define GIR_ACCESS_FRAGMENT_RW           (GIR_ACCESS_FRAGMENT_READ | GIR_ACCESS_FRAGMENT_WRITE)
#define GIR_ACCESS_FRAGMENT_UNIFORM_READ ((GirAccess)1 << 14)
#define GIR_ACCESS_COPY_READ             ((GirAccess)1 << 15)
#define GIR_ACCESS_COPY_WRITE            ((GirAccess)1 << 16)
#define GIR_ACCESS_COPY_RW               (GIR_ACCESS_COPY_READ | GIR_ACCESS_COPY_WRITE)
#define GIR_ACCESS_BLIT_READ             ((GirAccess)1 << 17)
#define GIR_ACCESS_BLIT_WRITE            ((GirAccess)1 << 18)
#define GIR_ACCESS_BLIT_RW               (GIR_ACCESS_BLIT_READ | GIR_ACCESS_BLIT_WRITE)
#define GIR_ACCESS_TASK_WRITE            ((GirAccess)1 << 19)
#define GIR_ACCESS_CLEAR                 ((GirAccess)1 << 20)
#define GIR_ACCESS_RESOLVE_READ          ((GirAccess)1 << 21)
#define GIR_ACCESS_RESOLVE_WRITE         ((GirAccess)1 << 22)
#define GIR_ACCESS_RESOLVE_RW            (GIR_ACCESS_RESOLVE_READ | GIR_ACCESS_RESOLVE_WRITE)
#define GIR_ACCESS_TRANSFER_READ                                                                   \
    (GIR_ACCESS_COPY_READ | GIR_ACCESS_BLIT_READ | GIR_ACCESS_RESOLVE_READ)
#define GIR_ACCESS_TRANSFER_WRITE                                                                  \
    (GIR_ACCESS_COPY_WRITE | GIR_ACCESS_BLIT_WRITE | GIR_ACCESS_CLEAR | GIR_ACCESS_RESOLVE_WRITE)
#define GIR_ACCESS_TRANSFER_RW          (GIR_ACCESS_TRANSFER_READ | GIR_ACCESS_TRANSFER_WRITE)
#define GIR_ACCESS_COMPUTE_READ         ((GirAccess)1 << 23)
#define GIR_ACCESS_COMPUTE_WRITE        ((GirAccess)1 << 24)
#define GIR_ACCESS_COMPUTE_RW           (GIR_ACCESS_COMPUTE_READ | GIR_ACCESS_COMPUTE_WRITE)
#define GIR_ACCESS_COMPUTE_SAMPLED      ((GirAccess)1 << 25)
#define GIR_ACCESS_COMPUTE_UNIFORM_READ ((GirAccess)1 << 26)
#define GIR_ACCESS_RAY_TRACING_READ     ((GirAccess)1 << 27)
#define GIR_ACCESS_RAY_TRACING_WRITE    ((GirAccess)1 << 28)
#define GIR_ACCESS_RAY_TRACING_RW       (GIR_ACCESS_RAY_TRACING_READ | GIR_ACCESS_RAY_TRACING_WRITE)
#define GIR_ACCESS_RAY_TRACING_SAMPLED  ((GirAccess)1 << 29)
#define GIR_ACCESS_RAY_TRACING_UNIFORM_READ           ((GirAccess)1 << 30)
#define GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ  ((GirAccess)1 << 31)
#define GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE ((GirAccess)1 << 32)
#define GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW                                                 \
    (GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ | GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE)
#define GIR_ACCESS_HOST_READ                    ((GirAccess)1 << 33)
#define GIR_ACCESS_HOST_WRITE                   ((GirAccess)1 << 34)
#define GIR_ACCESS_HOST_RW                      (GIR_ACCESS_HOST_READ | GIR_ACCESS_HOST_WRITE)
#define GIR_ACCESS_MEMORY_READ                  ((GirAccess)1 << 35)
#define GIR_ACCESS_MEMORY_WRITE                 ((GirAccess)1 << 36)
#define GIR_ACCESS_MEMORY_RW                    (GIR_ACCESS_MEMORY_READ | GIR_ACCESS_MEMORY_WRITE)
#define GIR_ACCESS_PRESENT                      ((GirAccess)1 << 37)
#define GIR_ACCESS_TASK_SAMPLED                 ((GirAccess)1 << 38)
#define GIR_ACCESS_TASK_READ                    ((GirAccess)1 << 39)
#define GIR_ACCESS_TASK_RW                      (GIR_ACCESS_TASK_READ | GIR_ACCESS_TASK_WRITE)
#define GIR_ACCESS_TASK_UNIFORM_READ            ((GirAccess)1 << 40)
#define GIR_ACCESS_VERTEX_WRITE                 ((GirAccess)1 << 41)
#define GIR_ACCESS_VERTEX_RW                    (GIR_ACCESS_VERTEX_READ | GIR_ACCESS_VERTEX_WRITE)
#define GIR_ACCESS_TESSELLATION_CONTROL_SAMPLED ((GirAccess)1 << 42)
#define GIR_ACCESS_TESSELLATION_CONTROL_READ    ((GirAccess)1 << 43)
#define GIR_ACCESS_TESSELLATION_CONTROL_WRITE   ((GirAccess)1 << 44)
#define GIR_ACCESS_TESSELLATION_CONTROL_RW                                                         \
    (GIR_ACCESS_TESSELLATION_CONTROL_READ | GIR_ACCESS_TESSELLATION_CONTROL_WRITE)
#define GIR_ACCESS_TESSELLATION_CONTROL_UNIFORM_READ ((GirAccess)1 << 45)
#define GIR_ACCESS_TESSELLATION_EVALUATION_SAMPLED   ((GirAccess)1 << 46)
#define GIR_ACCESS_TESSELLATION_EVALUATION_READ      ((GirAccess)1 << 47)
#define GIR_ACCESS_TESSELLATION_EVALUATION_WRITE     ((GirAccess)1 << 48)
#define GIR_ACCESS_TESSELLATION_EVALUATION_RW                                                      \
    (GIR_ACCESS_TESSELLATION_EVALUATION_READ | GIR_ACCESS_TESSELLATION_EVALUATION_WRITE)
#define GIR_ACCESS_TESSELLATION_EVALUATION_UNIFORM_READ ((GirAccess)1 << 49)
#define GIR_ACCESS_MESH_SAMPLED                         ((GirAccess)1 << 50)
#define GIR_ACCESS_MESH_READ                            ((GirAccess)1 << 51)
#define GIR_ACCESS_MESH_WRITE                           ((GirAccess)1 << 52)
#define GIR_ACCESS_MESH_RW                            (GIR_ACCESS_MESH_READ | GIR_ACCESS_MESH_WRITE)
#define GIR_ACCESS_MESH_UNIFORM_READ                  ((GirAccess)1 << 53)
#define GIR_ACCESS_INPUT_ATTACHMENT_READ              ((GirAccess)1 << 54)
#define GIR_ACCESS_VERTEX_ACCELERATION_STRUCTURE_READ ((GirAccess)1 << 55)
#define GIR_ACCESS_TESSELLATION_CONTROL_ACCELERATION_STRUCTURE_READ    ((GirAccess)1 << 56)
#define GIR_ACCESS_TESSELLATION_EVALUATION_ACCELERATION_STRUCTURE_READ ((GirAccess)1 << 57)
#define GIR_ACCESS_MESH_ACCELERATION_STRUCTURE_READ                    ((GirAccess)1 << 58)
#define GIR_ACCESS_FRAGMENT_ACCELERATION_STRUCTURE_READ                ((GirAccess)1 << 59)
#define GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ                 ((GirAccess)1 << 60)
#define GIR_ACCESS_TASK_ACCELERATION_STRUCTURE_READ                    ((GirAccess)1 << 61)
#define GIR_ACCESS_WRITES                                                                          \
    (GIR_ACCESS_COLOR_WRITE | GIR_ACCESS_DEPTH_STENCIL_WRITE | GIR_ACCESS_VERTEX_WRITE |           \
     GIR_ACCESS_TESSELLATION_CONTROL_WRITE | GIR_ACCESS_TESSELLATION_EVALUATION_WRITE |            \
     GIR_ACCESS_MESH_WRITE | GIR_ACCESS_TASK_WRITE | GIR_ACCESS_FRAGMENT_WRITE |                   \
     GIR_ACCESS_COMPUTE_WRITE | GIR_ACCESS_RAY_TRACING_WRITE | GIR_ACCESS_COPY_WRITE |             \
     GIR_ACCESS_BLIT_WRITE | GIR_ACCESS_CLEAR | GIR_ACCESS_RESOLVE_WRITE |                         \
     GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE | GIR_ACCESS_HOST_WRITE |                       \
     GIR_ACCESS_MEMORY_WRITE)

enum GirDomainFlag {
    GIR_DOMAIN_NONE = 0,
    GIR_DOMAIN_HOST = 1 << 0,
    GIR_DOMAIN_PRESENT = 1 << 1,
    GIR_DOMAIN_GRAPHICS = 1 << 2,
    GIR_DOMAIN_COMPUTE = 1 << 3,
    GIR_DOMAIN_TRANSFER = 1 << 4,
};
typedef enum GirDomainFlag GirDomainFlag;

GIR_EXTERN_C_END

#endif
