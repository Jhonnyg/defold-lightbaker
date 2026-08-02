#include <iostream>
#include <string>

#ifndef LIGHTMAP_BAKE_VERSION
#define LIGHTMAP_BAKE_VERSION "0.0.0"
#endif

namespace
{
    const char* const TOOL_NAME = "lightmap-bake";

    void PrintUsage(std::ostream& stream)
    {
        stream
            << "Usage: " << TOOL_NAME << " [--help] [--version] [--self-test]\n"
            << "\n"
            << "Defold Lightbaker host tool scaffold. Scene baking will be added "
               "in subsequent LB items.\n";
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        PrintUsage(std::cerr);
        return 2;
    }

    const std::string argument(argv[1]);
    if (argument == "--help" || argument == "-h")
    {
        PrintUsage(std::cout);
        return 0;
    }
    if (argument == "--version")
    {
        std::cout << TOOL_NAME << " " << LIGHTMAP_BAKE_VERSION << "\n";
        return 0;
    }
    if (argument == "--self-test")
    {
        std::cout
            << "{\"tool\":\"" << TOOL_NAME
            << "\",\"version\":\"" << LIGHTMAP_BAKE_VERSION
            << "\",\"status\":\"ok\"}\n";
        return 0;
    }

    std::cerr << "Unknown argument: " << argument << "\n";
    PrintUsage(std::cerr);
    return 2;
}
