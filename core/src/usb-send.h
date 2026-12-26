#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <exception>
#include <thread>
#include <vector>

namespace sanbot { struct BuiltCommand; }

struct libusb_device_handle;
struct libusb_context;
struct libusb_device;
struct libusb_config_descriptor;
struct libusb_interface;
struct libusb_interface_descriptor;
struct libusb_endpoint_descriptor;

class SanbotUsbManager {
public:
    using UsbListener = std::function<void(uint16_t pid, const std::vector<unsigned char>& data)>;
    enum class Target { DatabaseRoute, Head, Bottom, Both };

    static constexpr uint16_t VID = 0x0483;
    static constexpr uint16_t PID_BOTTOM = 0x5740;
    static constexpr uint16_t PID_HEAD   = 0x5741;

    static constexpr int WHAT_SEND_TO_HEAD   = 0x01;
    static constexpr int WHAT_SEND_TO_BOTTOM = 0x02;
    static constexpr int WHAT_SEND_TO_POINT  = 0x04;

    SanbotUsbManager();
    ~SanbotUsbManager();

    void send(const sanbot::BuiltCommand& command, Target target = Target::DatabaseRoute);
    // Raw sends queue frames. Drain to receive the first queued transfer error.
    void sendToHead(const std::vector<unsigned char>& frame);
    void sendToBottom(const std::vector<unsigned char>& frame);
    void sendToPoint(const std::vector<unsigned char>& routedFrameWithTag);
    void waitForPendingSends();
    bool takeControl();
    void setListener(UsbListener callback);
    void startListener();
    // Join from the owner thread. Rethrows any exception from the listener.
    void stopListener();

private:
    struct EndpointSet {
        libusb_device_handle* handle = nullptr;
        uint8_t outEp = 0;
        uint8_t inEp  = 0;
        int iface = -1;
        bool detachedDriver = false;
        int failCount = 0;
    };

    struct Message {
        int what;
        std::vector<unsigned char> data;
        std::shared_ptr<std::promise<void>> completion;
    };

    libusb_context* ctx = nullptr;
    EndpointSet bottom;
    EndpointSet head;

    std::thread worker;
    std::thread listenerWorker;
    std::mutex mtx;
    std::mutex usbMtx;
    std::mutex listenerMtx;
    std::condition_variable cv;
    std::condition_variable queueEmptyCv;
    std::queue<Message> msgQueue;
    std::exception_ptr sendError;
    std::exception_ptr listenerError;
    size_t activeMessages = 0;
    bool running = false;
    std::atomic<bool> listening{false};
    UsbListener listener;

    void enqueueMessage(int what, const std::vector<unsigned char>& data,
                        std::shared_ptr<std::promise<void>> completion = {});
    void sendLoop();
    void listenLoop();
    void handlePointMessage(const std::vector<unsigned char>& buffers);
    void sendToBothEndpoints(const std::vector<unsigned char>& frame);
    void sendBufferTo(EndpointSet& dev, uint16_t pid, const std::vector<unsigned char>& buf);
    std::vector<unsigned char> pollEndpoint(EndpointSet& dev, uint16_t pid);
    void openDevice(EndpointSet& dev, uint16_t pid);
    void closeDevice(EndpointSet& dev);
    bool claimInterface(libusb_device_handle* handle, int iface, bool autoDetach,
                        bool& detachedDriver);
    void notifyIdle();
};
