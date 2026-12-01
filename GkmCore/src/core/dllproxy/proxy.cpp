#include <windows.h>
#include <string>

extern "C"
{
	void* GetFileVersionInfoA_Original = nullptr;
	void* GetFileVersionInfoByHandle_Original = nullptr;
	void* GetFileVersionInfoExA_Original = nullptr;
	void* GetFileVersionInfoExW_Original = nullptr;
	void* GetFileVersionInfoSizeA_Original = nullptr;
	void* GetFileVersionInfoSizeExA_Original = nullptr;
	void* GetFileVersionInfoSizeExW_Original = nullptr;
	void* GetFileVersionInfoSizeW_Original = nullptr;
	void* GetFileVersionInfoW_Original = nullptr;
	void* VerFindFileA_Original = nullptr;
	void* VerFindFileW_Original = nullptr;
	void* VerInstallFileA_Original = nullptr;
	void* VerInstallFileW_Original = nullptr;
	void* VerLanguageNameA_Original = nullptr;
	void* VerLanguageNameW_Original = nullptr;
	void* VerQueryValueA_Original = nullptr;
	void* VerQueryValueW_Original = nullptr;
}

namespace
{
	class version_init
	{
	public:
		version_init()
		{
			std::string dll_path;
			dll_path.resize(MAX_PATH);
			dll_path.resize(GetSystemDirectoryA(dll_path.data(), MAX_PATH));

			dll_path += "\\version.dll";

			auto original_dll = LoadLibraryA(dll_path.data());
			if (!original_dll)
				return;

			auto load = [original_dll](const char* name) {
				return reinterpret_cast<void*>(GetProcAddress(original_dll, name));
			};
			GetFileVersionInfoA_Original = load("GetFileVersionInfoA");
			GetFileVersionInfoByHandle_Original = load("GetFileVersionInfoByHandle");
			GetFileVersionInfoExA_Original = load("GetFileVersionInfoExA");
			GetFileVersionInfoExW_Original = load("GetFileVersionInfoExW");
			GetFileVersionInfoSizeA_Original = load("GetFileVersionInfoSizeA");
			GetFileVersionInfoSizeExA_Original = load("GetFileVersionInfoSizeExA");
			GetFileVersionInfoSizeExW_Original = load("GetFileVersionInfoSizeExW");
			GetFileVersionInfoSizeW_Original = load("GetFileVersionInfoSizeW");
			GetFileVersionInfoW_Original = load("GetFileVersionInfoW");
			VerFindFileA_Original = load("VerFindFileA");
			VerFindFileW_Original = load("VerFindFileW");
			VerInstallFileA_Original = load("VerInstallFileA");
			VerInstallFileW_Original = load("VerInstallFileW");
			VerLanguageNameA_Original = load("VerLanguageNameA");
			VerLanguageNameW_Original = load("VerLanguageNameW");
			VerQueryValueA_Original = load("VerQueryValueA");
			VerQueryValueW_Original = load("VerQueryValueW");
		}
	};

	version_init init {};
}
