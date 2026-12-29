#pragma once

#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

// Complete the installed Village Halfpipe and enter its recorded review without writing a profile.
nlohmann::json check_halfpipe_event(const Installation& game);
} // namespace boarder
