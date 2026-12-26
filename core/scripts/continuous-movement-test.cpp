#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

using namespace std;

int main() {
  int result = 0;
  while (result == 0) {
    int repeats, delay, angle, speed;
    string direction;

    cout << "Repeats (0 to exit): ";
    if (!(cin >> repeats) || repeats == 0) {
      break;
    }
    cout << "\nDelay (ms): ";
    if (!(cin >> delay)) break;
    cout << "\nAngle: ";
    if (!(cin >> angle)) break;
    cout << "\nSpeed: ";
    if (!(cin >> speed)) break;
    cout << "\nDirection (up/down): ";
    if (!(cin >> direction)) break;

    if (repeats < 0 || delay < 0 || angle < 0 || speed < 0 ||
        (direction != "up" && direction != "down")) {
      cerr << "Invalid test parameters.\n";
      continue;
    }

    result = system("./smb take-control");
    if (result != 0) {
      cerr << "Could not take control.\n";
      break;
    }

    for (int i = 0; i < repeats; i++) {
      const string command = "./smb arm-relative left " + to_string(speed) +
                             " " + direction + " " + to_string(angle);
      result = system(command.c_str());
      if (result != 0) break;
      this_thread::sleep_for(chrono::milliseconds(delay));
    }
    const int stop_result = system("./smb arm-no-angle left 1 stop");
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
