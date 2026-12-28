#include "ride_schedules.hpp"
#include "installation.hpp"

#include <iostream>

int main(int argc, char** argv) try {
    using namespace boarder;
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: test_ride_schedules GAME_DIR [US_REFERENCE_ACTIONS]\n";
        return 2;
    }
    const Installation game(argv[1]);
    nlohmann::json result;
    if (argc == 3) {
        result["reference"] = schedules::route(game, argv[2]);
    } else {
        result["air"] = schedules::air(game);
        result["recovery"] = schedules::recovery(game);
        result["braking"] = schedules::braking(game);
        result["route"] = schedules::route(game, {});
    }
    std::cout << result.dump(2) << '\n';
} catch (const std::exception& error) {
    std::cerr << "Ride schedules: " << error.what() << '\n';
    return 1;
}
