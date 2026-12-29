#include "../src/common.h"

#include <winrt/base.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::wcerr << L"Usage: https.exe <image.png> <https://server> <answers|short|detailed|check>\n";
        return 2;
    }

    try {
        const auto token = tokenFromEnvironment();
        if (token.empty()) {
            std::wcerr << L"Set AIHELPER_TOKEN before starting the test.\n";
            return 2;
        }
        std::ifstream input(std::filesystem::path(argv[1]), std::ios::binary);
        if (!input) {
            std::wcerr << L"Could not open the PNG file.\n";
            return 2;
        }
        const std::vector<unsigned char> png((std::istreambuf_iterator<char>(input)),
                                             std::istreambuf_iterator<char>());

        Settings settings;
        settings.mockMode = false;
        settings.serverUrl = argv[2];
        settings.responseMode = argv[3];
        std::atomic_bool canceled{false};
        winrt::init_apartment();
        const auto answer = solve(settings, png, canceled, token);
        std::cout << winrt::to_string(answer) << '\n';
        return 0;
    } catch (const std::wstring& error) {
        std::cerr << winrt::to_string(error) << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
