// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/inventory.hpp"
#include <algorithm>
#include <ostream>
#include <set>

namespace vrca {
Inventory inspect_bundle(const Bundle& bundle, std::string source_hash) {
    Inventory inventory;
    inventory.source_hash = std::move(source_hash);
    inventory.engine_version = bundle.engine_version;
    for (const auto& member : bundle.members) {
        if ((member.flags & 4) == 0) {
            continue;
        }
        AssetFile asset_file;
        asset_file.member_path = member.path;
        asset_file.file = read_serialized_file(bundle.view(member));
        for (const auto& object : asset_file.file.objects) {
            Asset asset;
            asset.object = object;
            const auto& schema = asset_file.file.schemas[object.type_index];
            asset.class_id = schema.class_id;
            asset.class_name = schema.nodes.empty() ? "unknown" : schema.nodes.front().type;
            try {
                asset.value = decode_object(asset_file.file, object);
                if (const auto* name = asset.value->find("m_Name")) {
                    asset.name = name->string();
                }
                if (asset.class_id == 48 && asset.name.empty()) {
                    const auto* parsed = asset.value->find("m_ParsedForm");
                    const auto* name = parsed ? parsed->find("m_Name") : nullptr;
                    if (name) {
                        asset.name = name->string();
                    }
                }
            } catch (const Error& error) {
                asset.error = error.what();
                ++inventory.failed_objects;
            }
            asset_file.assets.push_back(std::move(asset));
        }
        std::map<std::int64_t, Asset*> assets_by_id;
        for (auto& asset : asset_file.assets) {
            assets_by_id.emplace(asset.object.path_id, &asset);
        }
        for (const auto& asset : asset_file.assets) {
            if (asset.class_id != 142 || !asset.value) {
                continue;
            }
            const auto* container = asset.value->find("m_Container");
            const auto* array = container ? container->array() : nullptr;
            if (!array) {
                continue;
            }
            for (const auto& pair : array->children) {
                const auto* first = pair.find("first");
                const auto* second = pair.find("second");
                const auto* reference = second ? second->find("asset") : nullptr;
                const auto pointer = reference ? as_pptr(*reference) : std::nullopt;
                if (first && pointer && pointer->file_id == 0) {
                    if (const auto found = assets_by_id.find(pointer->path_id);
                        found != assets_by_id.end()) {
                        found->second->container_paths.emplace_back(first->string());
                    }
                }
            }
        }
        std::map<std::int64_t, Asset*> transforms_by_game_object;
        for (auto& asset : asset_file.assets) {
            if (asset.class_id != 4 || !asset.value) {
                continue;
            }
            const auto* owner = asset.value->find("m_GameObject");
            const auto pointer = owner ? as_pptr(*owner) : std::nullopt;
            if (pointer && pointer->file_id == 0) {
                transforms_by_game_object.emplace(pointer->path_id, &asset);
            }
        }
        for (auto& asset : asset_file.assets) {
            std::int64_t game_object = asset.class_id == 1 ? asset.object.path_id : 0;
            if (asset.value && game_object == 0) {
                const auto* owner = asset.value->find("m_GameObject");
                const auto pointer = owner ? as_pptr(*owner) : std::nullopt;
                if (pointer && pointer->file_id == 0) {
                    game_object = pointer->path_id;
                }
            }
            if (game_object == 0) {
                continue;
            }
            const auto transform = transforms_by_game_object.find(game_object);
            if (transform == transforms_by_game_object.end()) {
                throw Error("GameObject has no Transform");
            }
            const Asset* current = transform->second;
            std::set<std::int64_t> visited;
            std::vector<std::string> names;
            while (current) {
                if (!visited.insert(current->object.path_id).second) {
                    throw Error("Transform hierarchy cycle");
                }
                const auto* owner_field = current->value->find("m_GameObject");
                const auto owner = owner_field ? as_pptr(*owner_field) : std::nullopt;
                if (!owner || owner->file_id != 0 || !assets_by_id.contains(owner->path_id)) {
                    throw Error("unresolved Transform owner");
                }
                const auto* owner_asset = assets_by_id.at(owner->path_id);
                names.push_back(owner_asset->name);
                asset.root_game_object = owner->path_id;
                const auto* parent_field = current->value->find("m_Father");
                const auto parent = parent_field ? as_pptr(*parent_field) : std::nullopt;
                if (!parent || parent->path_id == 0) {
                    break;
                }
                if (parent->file_id != 0 || !assets_by_id.contains(parent->path_id)) {
                    throw Error("unresolved Transform parent");
                }
                current = assets_by_id.at(parent->path_id);
                if (current->class_id != 4 || !current->value) {
                    throw Error("parent is not a decoded Transform");
                }
            }
            std::reverse(names.begin(), names.end());
            for (const auto& name : names) {
                if (!asset.hierarchy_path.empty()) {
                    asset.hierarchy_path += '/';
                }
                asset.hierarchy_path += name;
            }
        }
        inventory.files.push_back(std::move(asset_file));
    }
    if (inventory.files.empty()) {
        throw Error("bundle contains no flagged serialized files");
    }
    return inventory;
}
void write_inventory_json(std::ostream& output, const Bundle& bundle, const Inventory& inventory,
                          std::string_view match) {
    output << "{\"schema\":\"vrca.inventory\",\"version\":1,\"source_sha256\":"
           << json_string(inventory.source_hash)
           << ",\"engine_version\":" << json_string(inventory.engine_version)
           << ",\"complete\":" << (inventory.failed_objects == 0 ? "true" : "false")
           << ",\"failed_objects\":" << inventory.failed_objects << ",\"members\":[";
    for (std::size_t i = 0; i < bundle.members.size(); ++i) {
        const auto& member = bundle.members[i];
        if (i != 0) {
            output << ',';
        }
        output << "{\"path\":" << json_string(member.path) << ",\"offset\":" << member.offset
               << ",\"size\":" << member.size << ",\"flags\":" << member.flags
               << ",\"sha256\":" << json_string(sha256(bundle.view(member))) << '}';
    }
    output << "],\"files\":[";
    for (std::size_t i = 0; i < inventory.files.size(); ++i) {
        const auto& file = inventory.files[i];
        if (i != 0) {
            output << ',';
        }
        output << "{\"member\":" << json_string(file.member_path)
               << ",\"engine_version\":" << json_string(file.file.engine_version)
               << ",\"format_version\":" << file.file.format_version
               << ",\"platform\":" << file.file.platform
               << ",\"has_type_tree\":" << (file.file.has_type_tree ? "true" : "false")
               << ",\"object_count\":" << file.assets.size() << ",\"externals\":[";
        for (std::size_t j = 0; j < file.file.externals.size(); ++j) {
            if (j != 0) {
                output << ',';
            }
            const auto& external = file.file.externals[j];
            output << "{\"path\":" << json_string(external.path)
                   << ",\"guid\":" << json_string(external.guid) << '}';
        }
        output << "],\"assets\":[";
        bool first = true;
        for (const auto& asset : file.assets) {
            if (!match.empty() && asset.name.find(match) == std::string::npos &&
                asset.class_name.find(match) == std::string::npos &&
                asset.hierarchy_path.find(match) == std::string::npos &&
                file.member_path.find(match) == std::string::npos &&
                std::none_of(asset.container_paths.begin(), asset.container_paths.end(),
                             [&](const std::string& path) {
                                 return path.find(match) != std::string::npos;
                             })) {
                continue;
            }
            if (!first) {
                output << ',';
            }
            first = false;
            output << "{\"path_id\":" << asset.object.path_id << ",\"class_id\":" << asset.class_id
                   << ",\"class\":" << json_string(asset.class_name)
                   << ",\"name\":" << json_string(asset.name)
                   << ",\"offset\":" << asset.object.offset << ",\"size\":" << asset.object.size
                   << ",\"error\":" << json_string(asset.error)
                   << ",\"hierarchy_path\":" << json_string(asset.hierarchy_path)
                   << ",\"root_game_object\":" << asset.root_game_object
                   << ",\"container_paths\":[";
            for (std::size_t j = 0; j < asset.container_paths.size(); ++j) {
                if (j != 0) {
                    output << ',';
                }
                output << json_string(asset.container_paths[j]);
            }
            output << "]}";
        }
        output << "]}";
    }
    output << "]}\n";
}
} // namespace vrca
