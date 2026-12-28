// Encoders that are programs of their own.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace lv::convert {

// The parts of a command as a shell would divide it, with " and ' and \, but without anything else of a shell. Throws audio::Error
std::vector<std::string> splitCommand(const std::string& command);

// Has the program make a file from a WAV file. In the command, %s is the name of the WAV file and %d that of the new one; %% is %.
// Without %s, the program gets the WAV file as its standard input. Throws audio::Error with what the program said if it fails.
// read: called now and then with the part of the WAV file that the program has read, 0 to 1, as far as one can see that.
void checkCommand(const std::string& command); // throws if it cannot work
void runProgram(const std::string& command, const std::string& wav, const std::string& out, const std::atomic<bool>* cancel = nullptr,
                const std::function<void(double)>& read = {});

} // namespace lv::convert
