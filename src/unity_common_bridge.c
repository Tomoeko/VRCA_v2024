// SPDX-License-Identifier: GPL-3.0-only
#include "unity_common_bridge.h"
#include "common/executable_resource.h"
#include "common/process.h"
#include "common/sha256.h"
#include "io/lz4_decompress.h"
#include "io/lzma/LzmaDec.h"
#include "io/typetree.h"
#include <limits.h>

struct VrcaSchema {
    TypeTreeType type;
};
char* vrca_resource_path(const char* relative) {
    return common_executable_resource_find(NULL, relative);
}
int vrca_process_run(const char* const* arguments, uint32_t timeout_ms, int* exit_code) {
    return (int)common_process_run(arguments, timeout_ms, exit_code);
}
const char* vrca_process_status_name(int status) {
    return common_process_status_name((CommonProcessStatus)status);
}

VrcaSchema* vrca_schema_read(const uint8_t* bytes, size_t size, size_t* position, int has_tree,
                             int reference_type, int big_endian, uint32_t format_version) {
    if (format_version != 21U && format_version != 22U) {
        return NULL;
    }
    VrcaSchema* schema = calloc(1, sizeof(*schema));
    if (!schema) {
        return NULL;
    }
    ByteStream stream;
    stream_init(&stream, bytes, size);
    stream_set_endian(&stream, big_endian != 0);
    if (!stream_seek(&stream, *position) ||
        !typetree_read_type_ex(&schema->type, &stream, format_version, has_tree != 0,
            reference_type != 0, TYPETREE_SCHEMA_ALLOW_MANAGED_REGISTRY)) {
        vrca_schema_free(schema);
        return NULL;
    }
    *position = stream.position;
    return schema;
}

void vrca_schema_free(VrcaSchema* schema) {
    if (schema) {
        typetree_free_type(&schema->type);
        free(schema);
    }
}

int32_t vrca_schema_class_id(const VrcaSchema* schema) {
    return schema->type.type_id;
}
uint16_t vrca_schema_script_index(const VrcaSchema* schema) {
    return schema->type.script_type_index;
}
VrcaReferenceIdentity vrca_schema_reference_identity(const VrcaSchema* schema) {
    return (VrcaReferenceIdentity){schema->type.ref_class_name,
        schema->type.ref_namespace, schema->type.ref_asm_name};
}
size_t vrca_schema_node_count(const VrcaSchema* schema) {
    return (size_t)schema->type.node_count;
}
VrcaNodeView vrca_schema_node(const VrcaSchema* schema, size_t index) {
    const TypeTreeNode* node = &schema->type.nodes[index];
    VrcaNodeView view = {node->type_str, node->name_str, node->byte_size, node->meta_flags,
                         node->version,  node->level,    node->type_flags};
    return view;
}

static void* decoder_alloc(ISzAllocPtr allocator, size_t size) {
    (void)allocator;
    return malloc(size);
}
static void decoder_free(ISzAllocPtr allocator, void* address) {
    (void)allocator;
    free(address);
}

int vrca_decompress(unsigned kind, const uint8_t* source, size_t source_size, uint8_t* output,
                    size_t output_size) {
    uint8_t empty = 0;
    if (!output) {
        output = &empty;
    }
    if (kind == 0) {
        if (source_size != output_size) {
            return 0;
        }
        if (output_size) {
            memcpy(output, source, output_size);
        }
        return 1;
    }
    if (kind == 2 || kind == 3) {
        if (source_size > INT_MAX || output_size > INT_MAX) {
            return 0;
        }
        return lz4_decompress_safe(source, output, (int)source_size, (int)output_size) ==
               (int)output_size;
    }
    if (kind == 1 && source_size >= 5) {
        ISzAlloc allocator = {decoder_alloc, decoder_free};
        SizeT consumed = source_size - 5;
        SizeT produced = output_size;
        ELzmaStatus status;
        SRes result = LzmaDecode(output, &produced, source + 5, &consumed, source, 5,
                                 LZMA_FINISH_END, &status, &allocator);
        return result == SZ_OK && consumed == source_size - 5 && produced == output_size &&
               (status == LZMA_STATUS_FINISHED_WITH_MARK ||
                status == LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK);
    }
    return 0;
}

void vrca_sha256(const uint8_t* bytes, size_t size, char hex[65]) {
    uint8_t digest[COMMON_SHA256_DIGEST_SIZE];
    common_sha256(bytes, size, digest);
    common_sha256_digest_to_hex(digest, hex);
}

#ifdef VRCA_WITH_DXBC
#include "io/serialized_shader.h"
#include "io/shader_blob_archive.h"
#include "translation/shaderlab_emitter.h"

struct VrcaShaderArchive {
    ShaderBlobArchive archive;
};

static VrcaSchema* read_shader_value(const uint8_t* file, size_t file_size, size_t schema_offset,
                                     const uint8_t* object, size_t object_size, int big_endian,
                                     TypeTreeValue* value, char diagnostic[256]) {
    ByteStream header;
    uint32_t format_version;
    stream_init(&header, file, file_size);
    stream_set_endian(&header, true);
    if (!stream_seek(&header, 8) || !stream_read_uint32(&header, &format_version)) {
        snprintf(diagnostic, 256, "serialized header is truncated");
        return NULL;
    }
    VrcaSchema* schema =
        vrca_schema_read(file, file_size, &schema_offset, 1, 0, big_endian, format_version);
    if (!schema) {
        snprintf(diagnostic, 256, "schema read failed");
        return NULL;
    }
    ByteStream stream;
    stream_init(&stream, object, object_size);
    stream_set_endian(&stream, big_endian != 0);
    int node_index = 0;
    if (!typetree_parse_value_ex(&schema->type, &node_index, &stream, value,
                                 TYPETREE_PARSE_BORROW_BYTE_ARRAYS) ||
        node_index != schema->type.node_count || stream.position != object_size) {
        snprintf(diagnostic, 256, "DXBCSandbox TypeTree decoding failed");
        typetree_free_value(value);
        vrca_schema_free(schema);
        return NULL;
    }
    return schema;
}

VrcaShaderArchive* vrca_shader_archive_open(const uint8_t* file, size_t file_size,
                                            size_t schema_offset, const uint8_t* object,
                                            size_t object_size, int big_endian,
                                            char diagnostic[256]) {
    TypeTreeValue value = {0};
    VrcaSchema* schema = read_shader_value(file, file_size, schema_offset, object, object_size,
                                           big_endian, &value, diagnostic);
    if (!schema) {
        return NULL;
    }
    VrcaShaderArchive* result = calloc(1, sizeof(*result));
    if (!result) {
        snprintf(diagnostic, 256, "shader archive allocation failed");
    } else if (!shader_blob_archive_open(&value, 4, &result->archive)) {
        snprintf(diagnostic, 256, "D3D11 blob archive unavailable");
        vrca_shader_archive_close(result);
        result = NULL;
    }
    typetree_free_value(&value);
    vrca_schema_free(schema);
    return result;
}

void vrca_shader_archive_close(VrcaShaderArchive* archive) {
    if (archive) {
        shader_blob_archive_close(&archive->archive);
        free(archive);
    }
}

int vrca_shader_archive_dxbc(const VrcaShaderArchive* archive, int blob_index, int program_type,
                             const uint8_t** bytes, size_t* size, char diagnostic[256]) {
    const uint8_t* payload = NULL;
    size_t length = 0;
    if (!archive || !bytes || !size || blob_index < 0 ||
        !shader_blob_archive_get(&archive->archive, blob_index, &payload, &length)) {
        snprintf(diagnostic, 256, "variant blob reference is invalid");
        return 0;
    }
    PlayerSubProgramMetadata program = {0};
    ByteStream stream;
    stream_init(&stream, payload, length);
    DXBCContainerView view;
    const int valid = subprogram_metadata_parse_variant(&stream, &program) &&
                      program.program_type == program_type &&
                      dxbc_container_view_first(program.bytecode, program.bytecode_length, &view);
    if (valid) {
        *bytes = view.data;
        *size = view.size;
    } else {
        snprintf(diagnostic, 256, "unsupported variant wrapper, program type or DXBC container");
    }
    subprogram_metadata_free_variant(&program);
    return valid;
}

struct VrcaShaderBindings {
    PlayerSubProgramMetadata program;
    const uint8_t* parameters;
    size_t parameter_size;
};

VrcaShaderBindings* vrca_shader_bindings_open(const VrcaShaderArchive* archive, int blob_index,
                                              int parameter_index, int program_type,
                                              char diagnostic[256]) {
    const uint8_t* payload = NULL;
    size_t length = 0;
    if (!archive || blob_index < 0 || parameter_index < 0 ||
        !shader_blob_archive_get(&archive->archive, blob_index, &payload, &length)) {
        snprintf(diagnostic, 256, "shader binding variant reference is invalid");
        return NULL;
    }
    VrcaShaderBindings* result = calloc(1, sizeof(*result));
    if (!result) {
        snprintf(diagnostic, 256, "shader binding allocation failed");
        return NULL;
    }
    ByteStream stream;
    stream_init(&stream, payload, length);
    if (!subprogram_metadata_parse_variant(&stream, &result->program) ||
        result->program.program_type != program_type ||
        !shader_blob_archive_get(&archive->archive, parameter_index, &result->parameters,
                                 &result->parameter_size)) {
        snprintf(diagnostic, 256, "shader binding variant or parameter reference is invalid");
        vrca_shader_bindings_close(result);
        return NULL;
    }
    SerializedProgramParameters parameters;
    serialized_program_parameters_init(&parameters);
    stream_init(&stream, result->parameters, result->parameter_size);
    const int valid = subprogram_metadata_parse_parameters(&stream, &parameters);
    serialized_program_parameters_free(&parameters);
    if (!valid) {
        snprintf(diagnostic, 256, "shader parameter blob did not parse completely");
        vrca_shader_bindings_close(result);
        return NULL;
    }
    return result;
}

void vrca_shader_bindings_close(VrcaShaderBindings* bindings) {
    if (bindings) {
        subprogram_metadata_free_variant(&bindings->program);
        free(bindings);
    }
}

const uint8_t* vrca_shader_bindings_parameters(const VrcaShaderBindings* bindings, size_t* size) {
    *size = bindings->parameter_size;
    return bindings->parameters;
}
uint32_t vrca_shader_bindings_source_map(const VrcaShaderBindings* bindings) {
    return bindings->program.source_map;
}
size_t vrca_shader_bindings_count(const VrcaShaderBindings* bindings) {
    return (size_t)bindings->program.binding_count;
}
int vrca_shader_bindings_channel(const VrcaShaderBindings* bindings, size_t index,
                                 uint32_t* channel, uint32_t* component) {
    if (!bindings || !channel || !component || index >= (size_t)bindings->program.binding_count) {
        return 0;
    }
    *channel = bindings->program.bindings[index].channel;
    *component = bindings->program.bindings[index].component;
    return 1;
}

char* vrca_shader_candidate(const uint8_t* file, size_t file_size, size_t schema_offset,
                            const uint8_t* object, size_t object_size, int big_endian,
                            const char* engine_version, char diagnostic[256]) {
    TypeTreeValue value = {0};
    VrcaSchema* schema = read_shader_value(file, file_size, schema_offset, object, object_size,
                                           big_endian, &value, diagnostic);
    if (!schema) {
        return NULL;
    }
    SerializedShader shader;
    serialized_shader_init(&shader);
    ShaderBlobArchive archive = {0};
    StringBuilder source;
    sb_init(&source);
    char* result = NULL;
    SerializedShaderSchemaProfile profile;
    if (!serialized_shader_profile_from_unity_version(engine_version, &profile) ||
        !serialized_shader_parse_with_profile(&shader, &value, profile)) {
        snprintf(diagnostic, 256, "unsupported Shader projection for %s", engine_version);
        goto cleanup;
    }
    if (!shader_blob_archive_open(&value, 4, &archive)) {
        snprintf(diagnostic, 256, "D3D11 blob archive unavailable");
        goto cleanup;
    }
    ShaderLabCandidateDiagnostic emission;
    memset(&emission, 0, sizeof(emission));
    if (!shaderlab_emit_candidate_with_diagnostic(&shader, archive.entries, archive.entry_count,
                                                  archive.segments, archive.segment_lengths,
                                                  archive.segment_count, &source, &emission)) {
        snprintf(
            diagnostic, 256, "%s: %s; pass=%d stage=%d row=%d plan=%s; HLSL %s/%s %s[%d] reg=%d",
            shaderlab_candidate_status_name(emission.status),
            shaderlab_candidate_reason_name(&emission), emission.pass_index,
            emission.stage.stage_index, emission.stage.subprogram_index,
            shaderlab_variant_plan_status_name(emission.stage.variant_plan_status),
            hlsl_emit_phase_name(emission.stage.hlsl.phase),
            hlsl_emit_reason_name(emission.stage.hlsl.reason),
            hlsl_emit_metadata_kind_name(emission.stage.hlsl.metadata.kind),
            emission.stage.hlsl.metadata.record_index, emission.stage.hlsl.metadata.register_index);
        goto cleanup;
    }
    result = malloc(source.len + 1);
    if (result) {
        memcpy(result, source.buf, source.len);
        result[source.len] = 0;
        snprintf(diagnostic, 256, "source candidate; recompilation unverified");
    } else {
        snprintf(diagnostic, 256, "source allocation failed");
    }
cleanup:
    sb_free(&source);
    shader_blob_archive_close(&archive);
    serialized_shader_free(&shader);
    typetree_free_value(&value);
    vrca_schema_free(schema);
    return result;
}
void vrca_free_text(char* text) {
    free(text);
}
#endif
