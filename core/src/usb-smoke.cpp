#include "command-database.h"
#include "usb-send.h"

#include <iostream>
#include <stdexcept>

int main() try {
    SanbotUsbManager usb;
    const sanbot::BuiltCommand unrouted{.canonicalName = "Unrouted", .bytes = {0xA4}};
    const sanbot::BuiltCommand mismatched{
        .canonicalName = "Mismatch", .routeTag = 2, .bytes = {0xA4, 1}
    };
    for (const auto* command : {&unrouted, &mismatched}) {
        try {
            usb.send(*command);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("invalid frame was not rejected");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
