#include "command-database.h"
#include "control-catalogue.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) try {
    if (argc != 2) throw std::invalid_argument("expected SQLite catalogue path");
    const sanbot::CommandDatabase db(argv[1]);
    const auto head = db.buildCommand("head", {
        {"mode", "locate-absolute"}, {"lock", "both-lock"},
        {"horizontal", "85"}, {"vertical", "20"}
    });
    if (head.bytes != buildHeadLocateAbsolute(3, 85, 20))
        throw std::runtime_error("database and legacy head packets differ");
    const auto projector = db.buildCommand("ProjectorCommand", {{"switch", "on"}});
    const std::vector<uint8_t> expected{
        0xA4, 3, 0, 0, 0, 0, 0, 9, 1, 0, 0, 0, 0, 0, 0, 0,
        0xFF, 0xA5, 1, 0, 4, 4, 3, 1, 0xB1, 1
    };
    if (projector.bytes != expected || projector.routeTag != 1)
        throw std::runtime_error("unexpected projector packet");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
