// Where a visualisation takes the sound from: the player, or a file that is made into a video.
#pragma once
#include "audio/player.h"

#include <QObject>

namespace lv::ui {

class Hearing : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    virtual bool isPlaying() const = 0;
    virtual audio::Player::Sound sound(size_t frames) const = 0; // the latest ones heard, each channel
    std::vector<float> heard(size_t frames, uint32_t& rate) const { // the same, mixed to mono
        const auto all = sound(frames);
        rate = all.rate;
        std::vector<float> out(frames);
        for (size_t i = 0; i < all.samples.size(); ++i) out[i / all.channels] += all.samples[i];
        if (all.channels) for (float& v : out) v /= float(all.channels);
        return out;
    }
    virtual double apart() const { return 0; } // seconds of music between two pictures, for a video; 0: they are drawn as time passes

signals:
    void playingChanged(); // isPlaying()
};

} // namespace lv::ui
