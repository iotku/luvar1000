// Internet radio and files on web servers. Inside the audio engine; others use openNative() and fetchPlaylist().
#pragma once
#include "source.h"

namespace lv::audio {

using Stop = std::function<bool()>; // asked often while waiting for the network

class Connection : public Source {
public:
    virtual bool live() const = 0; // has no end, and cannot be continued where it broke off
};
std::unique_ptr<Connection> connectTo(const Track& track, Stop stop); // one attempt
Network networkNow(); // as set
std::string playlistAt(const std::string& address, Stop stop);
std::string textAt(const std::string& address, Stop stop);

// Reconnects by itself. Gives up when cancelled says so.
std::unique_ptr<Source> openStream(const Track& track);

} // namespace lv::audio
