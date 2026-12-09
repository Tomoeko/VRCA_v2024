// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Owned executable-relative resource path; caller releases it with free(). */
char* vrca_resource_path(const char* relative);

typedef struct VrcaSchema VrcaSchema;
typedef struct VrcaNodeView {
    const char* type;
    const char* name;
    int32_t byte_size;
    uint32_t meta_flags;
    uint16_t version;
    uint8_t level;
    uint8_t type_flags;
} VrcaNodeView;

/* Owned schema, borrowed input only during this call. All returned names live
 * until vrca_schema_free. No 2021 complete-reader policy is changed. */
VrcaSchema* vrca_schema_read(const uint8_t* bytes, size_t size, size_t* position, int has_tree,
                             int reference_type, int big_endian, uint32_t format_version);
void vrca_schema_free(VrcaSchema* schema);
int32_t vrca_schema_class_id(const VrcaSchema* schema);
uint16_t vrca_schema_script_index(const VrcaSchema* schema);
typedef struct VrcaReferenceIdentity {
    const char* class_name;
    const char* namespace_name;
    const char* assembly_name;
} VrcaReferenceIdentity;
/* Names borrow schema; ordinary types return three NULL pointers. */
VrcaReferenceIdentity vrca_schema_reference_identity(const VrcaSchema* schema);
size_t vrca_schema_node_count(const VrcaSchema* schema);
VrcaNodeView vrca_schema_node(const VrcaSchema* schema, size_t index);
int vrca_decompress(unsigned kind, const uint8_t* source, size_t source_size, uint8_t* output,
                    size_t output_size);
void vrca_sha256(const uint8_t* bytes, size_t size, char hex[65]);
int vrca_process_run(const char* const* arguments, uint32_t timeout_ms, int* exit_code);
const char* vrca_process_status_name(int status);
#ifdef VRCA_WITH_DXBC
typedef struct VrcaShaderArchive VrcaShaderArchive;
/* Owns decompressed archive segments. Returned DXBC spans remain valid until
 * close; the serialized input is borrowed only during open. This reads the
 * archive wire contract without granting a typed Shader schema certificate. */
VrcaShaderArchive* vrca_shader_archive_open(const uint8_t* file, size_t file_size,
                                            size_t schema_offset, const uint8_t* object,
                                            size_t object_size, int big_endian,
                                            char diagnostic[256]);
void vrca_shader_archive_close(VrcaShaderArchive* archive);
int vrca_shader_archive_dxbc(const VrcaShaderArchive* archive, int blob_index, int program_type,
                             const uint8_t** bytes, size_t* size, char diagnostic[256]);
typedef struct VrcaShaderBindings VrcaShaderBindings;
/* Owns decoded variant metadata. Parameter bytes borrow the archive until close.
 * Both player payloads must parse completely under the existing wire reader. */
VrcaShaderBindings* vrca_shader_bindings_open(const VrcaShaderArchive* archive, int blob_index,
                                              int parameter_index, int program_type,
                                              char diagnostic[256]);
void vrca_shader_bindings_close(VrcaShaderBindings* bindings);
const uint8_t* vrca_shader_bindings_parameters(const VrcaShaderBindings* bindings, size_t* size);
uint32_t vrca_shader_bindings_source_map(const VrcaShaderBindings* bindings);
size_t vrca_shader_bindings_count(const VrcaShaderBindings* bindings);
int vrca_shader_bindings_channel(const VrcaShaderBindings* bindings, size_t index,
                                 uint32_t* channel, uint32_t* component);
/* Returns owned source only on complete candidate emission. Caller releases
 * it with vrca_free_text. Projection never implies exact recompilation. */
char* vrca_shader_candidate(const uint8_t* file, size_t file_size, size_t schema_offset,
                            const uint8_t* object, size_t object_size, int big_endian,
                            const char* engine_version, char diagnostic[256]);
void vrca_free_text(char* text);
#endif
#ifdef __cplusplus
}
#endif
