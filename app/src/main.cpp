#include <iostream>
#include <string>

#ifndef GW_VERSION
#define GW_VERSION "0.0.0-unknown"
#endif

#ifndef GW_ENABLE_MOCK
#define GW_ENABLE_MOCK 0
#endif

namespace {

void print_usage(const char *prog_name) {
    std::cerr << "Usage: " << prog_name << " [--version|-v|--mode|--help|-h]\n";
}

const char *build_mode_name() {
#if GW_ENABLE_MOCK
    return "x86-mock";
#else
    return "imx6ull-hw";
#endif
}

const char *arch_name() {
#if defined(__arm__)
    return "ARM (32-bit)";
#elif defined(__x86_64__)
    return "x86_64";
#else
    return "unknown-arch";
#endif
}

}  // namespace

int main(int argc, char *argv[]) {
    if (argc == 2) {
        const std::string arg(argv[1]);
        if (arg == "--version" || arg == "-v") {
            std::cout << "imx6-edge-gw v" << GW_VERSION << "\n";
            return 0;
        }
        if (arg == "--mode") {
            std::cout << build_mode_name() << "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        std::cerr << "Error: unknown argument '" << arg << "'\n";
        print_usage(argv[0]);
        return 1;
    }

    if (argc > 2) {
        std::cerr << "Error: too many arguments\n";
        print_usage(argv[0]);
        return 1;
    }

    std::cout << "[imx6-edge-gw] version=" << GW_VERSION << " mode=" << build_mode_name()
              << " arch=" << arch_name() << "\n";
    return 0;
}