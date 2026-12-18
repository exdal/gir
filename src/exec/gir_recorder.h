#ifndef GIR_RECORDER_PRIVATE_H
#define GIR_RECORDER_PRIVATE_H

#include "base/gir_array.h"
#include "gir/gir_driver.h"

typedef struct GirExec GirExec;

typedef GIR_ARRAY(GirDriverDescriptor) GirDriverDescriptorArray;

struct GirRecorder {
    GirExec *exec;
    GirCommandList list;
    GirPipelineId pipeline;
    // sorted by set and binding
    GirDriverDescriptorArray descriptors;
    GirResult result;
    GIR_BOOL has_transferred;
};

#endif
