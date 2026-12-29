/* SPDX-License-Identifier: Apache-2.0 */
#include "application.hpp"
#include "single_instance.hpp"
#include "viewer_version.h"
#include <exception>
#include <iostream>

namespace
{

std::string arg_value(int argc, char **argv, const std::string &name, const std::string &fallback)
{
    for (int i = 1; i + 1 < argc; ++i)
        if (argv[i] == name)
            return argv[i + 1];
    return fallback;
}

} // namespace

int main(int argc, char **argv)
{
    try
    {
        if (argc == 2 && std::string(argv[1]) == "--version")
        {
            std::cout << "CamBold Viewer " CB_VIEWER_VERSION << '\n';
            return 0;
        }
        cambold::viewer::SingleInstance instance;
        if (!instance.is_primary())
        {
            instance.activate_existing();
            return 0;
        }
        cambold::viewer::ViewerApplication app(instance, arg_value(argc, argv, "--control-port", ""),
                                               arg_value(argc, argv, "--debug-port", ""),
                                               arg_value(argc, argv, "--device", ""));
        app.run();
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "CamBold Viewer error: " << error.what() << '\n';
        return 1;
    }
}
