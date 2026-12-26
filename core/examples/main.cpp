#include <command-database.h>
#ifdef SANBOT_EXAMPLE_USB
#include <usb-send.h>
#endif

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) try {
    const bool send = argc == 2 && std::string_view(argv[1]) == "--usb";
    if (argc != 1 && !send) throw std::invalid_argument("usage: sanbot-example [--usb]");

    const sanbot::CommandDatabase db(SANBOT_EXAMPLE_DB);
    const auto query = db.buildCommand("QueryProjectorSwitch", {});
    std::cout << query.canonicalName << ": " << query.bytes.size() << " bytes\n";
    if (send) {
#ifdef SANBOT_EXAMPLE_USB
        SanbotUsbManager usb;
        if (!usb.takeControl()) throw std::runtime_error("no Sanbot USB endpoint claimed");
        usb.send(query);
#else
        throw std::runtime_error("this build has no USB transport");
#endif
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
