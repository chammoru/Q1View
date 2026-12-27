#include <afxwin.h>
#include "../Viewer/BrowserDirectoryWin.h"
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace fs = std::filesystem;

static void Check(bool ok, const char* message)
{
	if (!ok) throw std::runtime_error(message);
}

static void Fixtures()
{
	auto root = fs::temp_directory_path() /
		(L"q1-dir-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
	Check(fs::create_directory(root), "create unique fixture");
	struct Cleanup {
		fs::path path;
		~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
	} cleanup{root};
	for (bool fallback : {false, true}) {
		auto empty = q1view::ReadBrowserDirectoryImpl(root.native(), fallback);
		Check(!empty.error && empty.files.empty() && empty.directories.empty(), "empty directory");
		auto missing = q1view::ReadBrowserDirectoryImpl((root / L"absent").native(), fallback);
		Check(missing.error == ERROR_PATH_NOT_FOUND || missing.error == ERROR_FILE_NOT_FOUND, "missing directory");
	}
	for (auto name : {L"visible", L"hidden", L"system"})
		Check(fs::create_directory(root / name), "create subdirectory");
	Check(SetFileAttributesW((root / L"hidden").c_str(), FILE_ATTRIBUTE_HIDDEN), "hide directory");
	Check(SetFileAttributesW((root / L"system").c_str(), FILE_ATTRIBUTE_SYSTEM), "system directory");
	auto create = [&](const std::wstring& name, DWORD attributes = FILE_ATTRIBUTE_NORMAL) {
		HANDLE h = CreateFileW((root / name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, attributes, nullptr);
		Check(h != INVALID_HANDLE_VALUE, "create file");
		CloseHandle(h);
	};
	for (auto name : {L"2.png", L"10.png", L"a.png", L"B.png", L"\uD55C\uAE00.txt"}) create(name);
	create(std::wstring(140, L'z') + L".jpg");
	create(L"hidden.png", FILE_ATTRIBUTE_HIDDEN);
	for (int i = 0; i < 3000; ++i) create(L"frame" + std::to_wstring(i));
	std::vector<CString> legacy;
	q1view::CollectSortedFilePaths((root / L"*").c_str(), legacy);
	Check(legacy.size() == 3007, "legacy count");
	for (bool fallback : {false, true}) {
		auto result = q1view::ReadBrowserDirectoryImpl(root.native(), fallback);
		Check(!result.error && result.usedNativeQuery != fallback, "expected enumeration backend");
		Check(result.directories == std::vector<std::wstring>{(root / L"visible").native()}, "directory filtering");
		Check(result.files.size() == legacy.size(), "file count");
		for (size_t i = 0; i < legacy.size(); ++i)
			Check(legacy[i] == result.files[i].c_str(), "legacy order mismatch");
		Check(result.files[0] == (root / L"10.png").native() && result.files[1] == (root / L"2.png").native() &&
			result.files[2] == (root / L"a.png").native() && result.files[3] == (root / L"B.png").native(), "ordinal order");
	}
	puts("Native and fallback matched all 3007 files and directory filters.");
}

int wmain(int argc, wchar_t** argv)
{
	if (!AfxWinInit(GetModuleHandleW(nullptr), nullptr, GetCommandLineW(), 0)) return 2;
	if (argc == 1) {
		try { Fixtures(); }
		catch (const std::exception& error) { fprintf(stderr, "%s\n", error.what()); return 1; }
	}
	for (int i = 1; i < argc; ++i) {
		CString folder = argv[i];
		WCHAR full[MAX_PATH];
		DWORD n = GetFullPathNameW(folder, MAX_PATH, full, nullptr);
		if (!n || n >= MAX_PATH) return 2;
		folder = full;
		if (folder.Right(1) != L"\\") folder += L"\\";
		std::vector<CString> legacy;
		auto start = GetTickCount64();
		q1view::CollectSortedFilePaths(folder + L"*", legacy);
		auto middle = GetTickCount64();
		auto result = q1view::ReadBrowserDirectory(folder.GetString());
		auto end = GetTickCount64();
		if (!result.usedNativeQuery || result.error || legacy.size() != result.files.size()) return 1;
		for (size_t j = 0; j < legacy.size(); ++j)
			if (legacy[j] != result.files[j].c_str()) return 1;
		printf("Matched %zu files in order (legacy %llu ms, browser %llu ms)\n",
			legacy.size(), middle - start, end - middle);
	}
	return 0;
}
