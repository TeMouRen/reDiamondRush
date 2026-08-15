#pragma once

namespace dr {

struct InputState {
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool action = false;
    bool back = false;
    bool suicide = false;
};

}  // namespace dr
