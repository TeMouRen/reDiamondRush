#pragma once

namespace dr {

class AudioSystem {
public:
    void set_enabled(bool enabled);
    [[nodiscard]] bool enabled() const;

private:
    bool enabled_ = true;
};

}  // namespace dr
