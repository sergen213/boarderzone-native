#include "rider_bounds.hpp"
#include "remote_rider.hpp"

namespace boarder {
namespace {
// G 101c0870: four points along board Z, then four along body Y.
constexpr std::array radii{.19f, .19f, .19f, .19f, .23f, .33f, .23f, .23f};
constexpr float padding = .005f;

// HTL 100021d0 adds the origin before storing the world point.
glm::vec3 along(glm::vec3 origin, const RideBasis& rotation, int axis, double offset) {
    for (int k = 0; k < 3; ++k) origin[k] = float(origin[k] + rotation[k * 3 + axis] * offset);
    return origin;
}

std::array<glm::vec3, 8> centers(const RideBody& body, const BoardFrame& board) {
    // G 10083cb0 uses two independent world transforms.
    const auto board_z = [&](float z) { return along(board.position, board.rotation, 2, z); };
    const auto body_y = [&](float y) { return along(body.position, body.rotation, 1, y); };
    return {board_z(.52f), board_z(.175f), board_z(-.175f), board_z(-.52f),
            body_y(-.75f), body_y(-.25f), body_y(.15f), body_y(.5f)};
}

bool within(glm::vec3 a, glm::vec3 b, float reach) {
    // HTL 100054a0 keeps the differences and squared distance in registers.
    const auto d = glm::dvec3(a) - glm::dvec3(b);
    return d.z * d.z + d.y * d.y + d.x * d.x < double(reach) * reach;
}

bool narrow_overlap(const RideBody& first, const BoardFrame& first_board,
                    const RideBody& second, const BoardFrame& second_board) {
    const auto a = centers(first, first_board);
    const auto b = centers(second, second_board);
    for (std::size_t i = 0; i < a.size(); ++i) {
        // G 1000265c rounds the padded first radius before adding the second.
        const float padded = radii[i] + padding;
        for (std::size_t j = 0; j < b.size(); ++j) {
            if (within(a[i], b[j], padded + radii[j])) return true;
        }
    }
    return false;
}
} // namespace

bool riders_overlap(const RideBody& first, const BoardFrame& first_board,
                    const RideBody& second, const BoardFrame& second_board) {
    // G 100025ca / 10097630: both broad spheres are centered on physics.
    constexpr float reach = 1.3f + 1.3f + padding;
    return within(first.position, second.position, reach) && narrow_overlap(first, first_board, second, second_board);
}

bool riders_overlap(const RideBody& local, const BoardFrame& board, const RemoteRider& remote, unsigned lane) {
    // G 100831f0 withholds the model until both sample timestamps exist.
    if (!remote.ready()) return false;
    // G 10082480: the received model uses a larger broad sphere. Only
    // place its board after this gate; 101c05fc matches the local spheres.
    constexpr float reach = float(double(1.3f) + 1.4f + padding);
    return within(local.position, remote.body().position, reach) &&
           narrow_overlap(local, board, remote.body(), remote.board(lane));
}
} // namespace boarder
