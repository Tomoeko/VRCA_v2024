// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#include <bit>
#include <charconv>
#include <cstdint>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#include <windows.h>

namespace {
using Bytes = std::vector<std::uint8_t>;
struct ModuleDeleter {
    void operator()(HINSTANCE module) const {
        FreeLibrary(module);
    }
};
using Module = std::unique_ptr<std::remove_pointer_t<HMODULE>, ModuleDeleter>;
struct BlobDeleter {
    void operator()(ID3DBlob* blob) const {
        blob->Release();
    }
};
using Blob = std::unique_ptr<ID3DBlob, BlobDeleter>;
using Compile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                 LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
using Disassemble = HRESULT(WINAPI*)(LPCVOID, SIZE_T, UINT, LPCSTR, ID3DBlob**);
using Strip = HRESULT(WINAPI*)(LPCVOID, SIZE_T, UINT, ID3DBlob**);

int fail(std::string_view message) {
    std::cerr << "vrca-d3d-worker: " << message << '\n';
    return 1;
}
std::optional<Bytes> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return std::nullopt;
    }
    const auto length = input.tellg();
    if (length < 0 || length > 64 * 1024 * 1024) {
        return std::nullopt;
    }
    Bytes bytes(static_cast<std::size_t>(length));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) {
        return std::nullopt;
    }
    return bytes;
}
bool write_new_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    const std::filesystem::path staging(path.wstring() + L".staging");
    const auto file = CreateFileW(staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool complete =
        bytes.size() <= MAXDWORD &&
        WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
        written == bytes.size();
    const bool closed = CloseHandle(file) != 0;
    if (!complete || !closed) {
        DeleteFileW(staging.c_str());
        return false;
    }
    if (!MoveFileExW(staging.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(staging.c_str());
        return false;
    }
    return true;
}
std::optional<std::string> ascii(std::wstring_view text) {
    std::string result;
    for (const auto character : text) {
        if (character < 32 || character > 126) {
            return std::nullopt;
        }
        result += static_cast<char>(character);
    }
    return result;
}
std::optional<std::uint32_t> parse_flags(std::wstring_view argument) {
    const auto text = ascii(argument);
    if (!text) {
        return std::nullopt;
    }
    std::uint32_t result = 0;
    const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), result);
    if (error != std::errc() || end != text->data() + text->size()) {
        return std::nullopt;
    }
    return result;
}
template <typename Function> Function resolve(HMODULE module, const char* name) {
    const auto address = GetProcAddress(module, name);
    if (!address) {
        return nullptr;
    }
    static_assert(sizeof(Function) == sizeof(address));
    return std::bit_cast<Function>(address);
}
int run(int argc, wchar_t** argv) {
    if (argc < 2) {
        return fail("compile DLL SOURCE ENTRY PROFILE FLAGS OUTPUT | strip DLL DXBC FLAGS OUTPUT | "
                    "disassemble DLL DXBC OUTPUT");
    }
    const std::wstring_view operation = argv[1];
    if ((operation == L"compile" && argc != 8) || (operation == L"disassemble" && argc != 5) ||
        (operation == L"strip" && argc != 6) ||
        (operation != L"compile" && operation != L"disassemble" && operation != L"strip")) {
        return fail("invalid compiler worker arguments");
    }
    std::error_code path_error;
    const auto library_path = std::filesystem::absolute(argv[2], path_error);
    if (path_error) {
        return fail("cannot resolve compiler DLL path");
    }
    const Module library(LoadLibraryW(library_path.c_str()));
    if (!library) {
        return fail("cannot load explicitly selected compiler DLL");
    }
    const auto input = read_file(argv[3]);
    if (!input) {
        return fail("cannot read complete input file within 64 MiB limit");
    }
    ID3DBlob* raw_code = nullptr;
    Blob code;
    HRESULT status;
    if (operation == L"compile") {
        const auto entry = ascii(argv[4]);
        const auto profile = ascii(argv[5]);
        if (!entry || !profile) {
            return fail("entry point and profile must be ASCII");
        }
        const auto flags = parse_flags(argv[6]);
        if (!flags) {
            return fail("flags must be a decimal unsigned 32-bit integer");
        }
        const auto compile = resolve<Compile>(library.get(), "D3DCompile");
        if (!compile) {
            return fail("compiler export is absent: D3DCompile");
        }
        ID3DBlob* raw_diagnostics = nullptr;
        status = compile(input->data(), input->size(), "", nullptr, nullptr, entry->c_str(),
                         profile->c_str(), *flags, 0, &raw_code, &raw_diagnostics);
        code.reset(raw_code);
        const Blob diagnostics(raw_diagnostics);
        if (diagnostics) {
            const auto size = diagnostics->GetBufferSize();
            if (size > 1024 * 1024) {
                return fail("compiler diagnostics exceed 1 MiB");
            }
            std::cerr.write(static_cast<const char*>(diagnostics->GetBufferPointer()),
                            static_cast<std::streamsize>(size));
        }
    } else if (operation == L"strip") {
        const auto flags = parse_flags(argv[4]);
        if (!flags) {
            return fail("strip flags must be a decimal unsigned 32-bit integer");
        }
        const auto strip = resolve<Strip>(library.get(), "D3DStripShader");
        if (!strip) {
            return fail("compiler export is absent: D3DStripShader");
        }
        status = strip(input->data(), input->size(), *flags, &raw_code);
        code.reset(raw_code);
    } else {
        const auto disassemble = resolve<Disassemble>(library.get(), "D3DDisassemble");
        if (!disassemble) {
            return fail("compiler export is absent: D3DDisassemble");
        }
        status = disassemble(input->data(), input->size(), 0, nullptr, &raw_code);
        code.reset(raw_code);
    }
    if (FAILED(status) || !code || code->GetBufferSize() == 0 ||
        code->GetBufferSize() > 64 * 1024 * 1024) {
        return fail("D3D compiler operation failed");
    }
    const auto* bytes = static_cast<const std::uint8_t*>(code->GetBufferPointer());
    const auto output_index = operation == L"compile" ? 7 : operation == L"strip" ? 5 : 4;
    if (!write_new_file(argv[output_index], {bytes, code->GetBufferSize()})) {
        return fail("cannot publish complete output without replacement");
    }
    return 0;
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "vrca-d3d-worker: " << error.what() << '\n';
        return 1;
    }
}
