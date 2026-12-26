#include <algorithm>
#include <chrono>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

using namespace std;

// Packet preview limits. Live movement requires verified actuator protection.
constexpr int maxRepeats = 10;
constexpr int maxTotalAngle = 30;
constexpr int maxStepAngle = 10;
constexpr int maxPreviewSpeed = 5;
constexpr char preview[] = "./smb --test --debug ";

static bool prompt(const char* label, string& answer) {
  cout << label;
  return getline(cin, answer) && answer != "q";
}

static bool readNumber(const char* label, int min, int max, int& value) {
  string answer;
  while (prompt(label, answer)) {
    const char* end = answer.data() + answer.size();
    auto [next, error] = from_chars(answer.data(), end, value);
    if (error == errc{} && next == end && value >= min && value <= max)
      return true;
    cerr << "Enter a whole number from " << min << " to " << max << ", or q to quit.\n";
  }
  return false;
}

enum class Limb { LeftArm, RightArm, BothArms, Head, Wheels };

static optional<Limb> selectLimb() {
  string answer;
  while (prompt("Limb [1 left arm] (? for options, q to quit): ", answer)) {
    if (answer.empty() || answer == "1") return Limb::LeftArm;
    if (answer == "2") return Limb::RightArm;
    if (answer == "3") return Limb::BothArms;
    if (answer == "4") return Limb::Head;
    if (answer == "5") return Limb::Wheels;
    if (answer != "?") cerr << "Invalid limb selection.\n";
    cout << "1. Left arm (default)\n2. Right arm\n3. Both arms\n4. Head\n5. Wheels\n";
  }
  return nullopt;
}

static bool readDirection(Limb limb, string& direction) {
  const bool vertical = limb != Limb::Wheels;
  const bool horizontal = limb == Limb::Head || limb == Limb::Wheels;
  const char* choices = limb == Limb::Head ? "up/down/left/right" :
                        horizontal ? "left/right" : "up/down";
  const string label = string("Direction (") + choices + "): ";
  while (prompt(label.c_str(), direction)) {
    if ((vertical && (direction == "up" || direction == "down")) ||
        (horizontal && (direction == "left" || direction == "right")))
      return true;
    cerr << "Enter " << choices << ", or q to quit.\n";
  }
  return false;
}

int main(int argc, char** argv) {
  if (argc != 1 && (argc != 2 || string_view(argv[1]) != "--dry-run")) {
    cerr << "Usage: continuous-movement-test [--dry-run]\n";
    return 2;
  }
  cout << "Packet preview only. Live actuator protection is unverified.\n";
  int result = 0;
  while (result == 0) {
    int repeats, delay, angle, speed = 0;
    string direction;

    const auto limb = selectLimb();
    if (!limb || !readNumber("Repeats (0 to exit): ", 0, maxRepeats, repeats) ||
        repeats == 0 ||
        !readNumber("Delay (ms): ", 0, 5000, delay) ||
        !readNumber("Angle: ", 1, min(maxStepAngle, maxTotalAngle / repeats), angle) ||
        (*limb != Limb::Head && !readNumber("Speed: ", 1, maxPreviewSpeed, speed)) ||
        !readDirection(*limb, direction)) {
      break;
    }
    string command, stop;
    if (*limb == Limb::Head) {
      command = "head-relative " + direction + " " + to_string(angle);
      stop = "head-no-angle stop 0";
    } else if (*limb == Limb::Wheels) {
      // The original relative-rotation mode uses 1/2/0 for left/right/stop.
      // CLI direction names share a table across modes, so pass these bytes.
      command = string("wheel-relative ") + (direction == "left" ? "1 " : "2 ") + to_string(speed) +
                " " + to_string(angle);
      stop = "wheel-relative 0 0 0";
    } else {
      const string arm = *limb == Limb::LeftArm ? "left" :
                         *limb == Limb::RightArm ? "right" : "both";
      command = "arm-relative " + arm + " " + to_string(speed) +
                " " + direction + " " + to_string(angle);
      stop = "arm-no-angle " + arm + " 1 stop";
    }

    command.insert(0, preview);
    stop.insert(0, preview);
    for (int i = 0; i < repeats; i++) {
      result = system(command.c_str());
      if (result != 0) break;
      this_thread::sleep_for(chrono::milliseconds(delay));
    }
    const int stop_result = system(stop.c_str());
    if (stop_result != 0) {
      cerr << "Stop packet preview failed.\n";
      return 1;
    }
    if (result != 0) {
      cerr << "Movement packet preview failed. Stop packet preview completed.\n";
      return 1;
    }
  }
  return result == 0 ? 0 : 1;
}
