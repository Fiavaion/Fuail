// File dialogs on Windows: the common item dialog (IFileOpenDialog, IFileSaveDialog).
#include "file_dialog.hpp"

#include <fuail/core/paths.hpp>

#include <filesystem>
#include <string>
#include <system_error>
#include <windows.h>
// After windows.h, which they need.
#include <shobjidl.h>
#include <wrl/client.h>

namespace fuail::app {

namespace {

using Microsoft::WRL::ComPtr;

// The Windows flag enums are signed; their values are combined as the unsigned words they are.
template <typename Flag>
constexpr DWORD bits(Flag flag) {
    return static_cast<DWORD>(flag);
}

std::wstring wide(const std::string& utf8) {
    return to_path(utf8).wstring();
}

// COM for this thread while a dialog is up; the dialogs need a single-threaded apartment.
class ComScope {
public:
    ComScope()
        : ok_(SUCCEEDED(CoInitializeEx(nullptr, bits(COINIT_APARTMENTTHREADED) |
                                                    bits(COINIT_DISABLE_OLE1DDE)))) {}
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ComScope(ComScope&&) = delete;
    ComScope& operator=(ComScope&&) = delete;
    ~ComScope() {
        if (ok_) {
            CoUninitialize();
        }
    }

private:
    bool ok_;
};

// Opens the dialog where `start` points: in the folder it names, or beside the file it names.
void start_in(IFileDialog& dialog, Browse kind, const std::string& start) {
    if (start.empty()) {
        return;
    }
    std::error_code error;
    const std::filesystem::path path = std::filesystem::absolute(to_path(start), error);
    if (error) {
        return;
    }
    const bool is_folder = std::filesystem::is_directory(path, error);
    const std::filesystem::path folder = is_folder ? path : path.parent_path();
    ComPtr<IShellItem> item;
    if (std::filesystem::is_directory(folder, error) &&
        SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        dialog.SetFolder(item.Get());
    }
    if (!is_folder && kind == Browse::save_file && path.has_filename()) {
        dialog.SetFileName(path.filename().c_str());
    }
}

} // namespace

bool can_browse() {
    return true;
}

std::optional<std::string> browse(const FileDialog& request, const std::string& start) {
    const ComScope com;
    ComPtr<IFileDialog> dialog;
    const CLSID kind =
        request.kind == Browse::save_file ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    if (FAILED(CoCreateInstance(kind, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return std::nullopt;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= bits(FOS_FORCEFILESYSTEM) | bits(FOS_PATHMUSTEXIST);
    switch (request.kind) {
    case Browse::open_file:
        options |= bits(FOS_FILEMUSTEXIST);
        break;
    case Browse::save_file:
        options |= bits(FOS_OVERWRITEPROMPT);
        break;
    case Browse::folder:
        options |= bits(FOS_PICKFOLDERS);
        break;
    }
    dialog->SetOptions(options);
    dialog->SetTitle(wide(request.title).c_str());
    const std::wstring type_name = wide(request.type_name);
    const std::wstring extension = wide(request.extension);
    std::wstring pattern = L"*." + extension;
    for (const std::string& more : request.more_extensions) {
        pattern += L";*." + wide(more);
    }
    if (request.kind != Browse::folder && !extension.empty()) {
        const COMDLG_FILTERSPEC filter{type_name.c_str(), pattern.c_str()};
        dialog->SetFileTypes(1, &filter);
        dialog->SetDefaultExtension(extension.c_str());
    }
    start_in(*dialog.Get(), request.kind, start);
    // Owned by the application's window, which it keeps modal while it is open.
    if (FAILED(dialog->Show(GetActiveWindow()))) {
        return std::nullopt; // cancelled
    }
    ComPtr<IShellItem> result;
    PWSTR name = nullptr;
    if (FAILED(dialog->GetResult(&result)) ||
        FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
        return std::nullopt;
    }
    std::string chosen = path_text(std::filesystem::path(name));
    CoTaskMemFree(name);
    return chosen;
}

} // namespace fuail::app
