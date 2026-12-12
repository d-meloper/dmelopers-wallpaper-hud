#include "native/domains/assets/asset_library.hpp"
#include <objbase.h>
#include <iostream>

int wmain(int argc,wchar_t** argv) {
    if (argc!=4) {
        std::wcerr<<L"Usage: HudBuiltinAssetCompiler <source> <archive> <pin.json>\n";
        return 2;
    }
    const auto initialized=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(initialized)) return 1;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    try {
        hud::LibraryManager::compileBuiltinAsset(argv[1],argv[2],argv[3]);
        return 0;
    } catch (HRESULT status) {
        std::wcerr<<L"Built-in asset compilation failed (HRESULT 0x"<<std::hex<<static_cast<unsigned long>(status)<<L").\n";
    } catch (const std::wstring& error) {
        std::wcerr<<error<<L'\n';
    } catch (const std::exception& error) {
        std::cerr<<"Built-in asset compilation failed: "<<error.what()<<'\n';
    } catch (...) {
        std::cerr<<"Built-in asset compilation failed.\n";
    }
    return 1;
}
