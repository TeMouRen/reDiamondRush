#include "audio/audio_system.hpp"

namespace dr {

void AudioSystem::set_enabled(bool enabled) {
    enabled_ = enabled;
}

bool AudioSystem::enabled() const {
    return enabled_;
}

}  // namespace dr
