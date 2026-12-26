#include <chrono>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

using namespace std;

static bool prompt(const char* label, string& answer) {
  cout << label;
  return getline(cin, answer) && answer != "q";
}

static bool readNumber(const char* label, int max, int& value) {
  string answer;
  while (prompt(label, answer)) {
    const char* end = answer.data() + answer.size();
    auto [next, error] = from_chars(answer.data(), end, value);
    if (error == errc{} && next == end && value >= 0 && value <= max)
      return true;
    cerr << "Enter a whole number from 0 to " << max << ", or q to quit.\n";
  }
  return false;
}

static const char* selectArm() {
  string answer;
  while (prompt("Limb [1 left arm] (? for options, q to quit): ", answer)) {
    if (answer.empty() || answer == "1") return "left";
    if (answer == "2") return "right";
    if (answer == "3") return "both";
    if (answer != "?") cerr << "Invalid limb selection.\n";
    cout << "1. Left arm (default)\n2. Right arm\n3. Both arms\n";
  }
  return nullptr;
}

int main() {
  int result = 0;
  while (result == 0) {
    int repeats, delay, angle, speed;
    string direction;

    const char* arm = selectArm();
    if (!arm || !readNumber("Repeats (0 to exit): ", numeric_limits<int>::max(), repeats) ||
        repeats == 0 ||
        !readNumber("Delay (ms): ", numeric_limits<int>::max(), delay) ||
        !readNumber("Angle: ", 65535, angle) ||
        !readNumber("Speed: ", 255, speed)) {
      break;
    }
    while (true) {
      if (!prompt("Direction (up/down): ", direction)) return 0;
      if (direction == "up" || direction == "down") break;
      cerr << "Enter up, down, or q to quit.\n";
    }

    result = system("./smb take-control");
    if (result != 0) {
      cerr << "Could not take control.\n";
      break;
    }

    for (int i = 0; i < repeats; i++) {
      const string command = string("./smb arm-relative ") + arm + " " + to_string(speed) +
                             " " + direction + " " + to_string(angle);
      result = system(command.c_str());
      if (result != 0) break;
      this_thread::sleep_for(chrono::milliseconds(delay));
    }
    const string stop = string("./smb arm-no-angle ") + arm + " 1 stop";
    const int stop_result = system(stop.c_str());
    if (stop_result != 0) {
      cerr << "Stop command failed. Use the physical emergency stop.\n";
      return 1;
    }
    if (result != 0) {
      cerr << "Movement command failed; stop sent.\n";
      return 1;
    }
  }
  return result == 0 ? 0 : 1;
}
