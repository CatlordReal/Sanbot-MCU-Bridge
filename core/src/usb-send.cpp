#include "usb-send.h"
#include "command-database.h"

#include <libusb.h>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>
using namespace std;

namespace {
constexpr int sendToBoth = 0x03;

void validateRoute(const vector<unsigned char>& frame) {
    if (frame.size() < 2 || frame.back() < 1 || frame.back() > 3)
        throw invalid_argument("routed frame must end with route tag 0x01, 0x02, or 0x03");
}
}

SanbotUsbManager::SanbotUsbManager() {
    if (libusb_init(&ctx) != 0) {
        throw runtime_error("libusb_init failed");
    }
    running = true;
    try {
        worker = thread(&SanbotUsbManager::sendLoop, this);
    } catch (...) {
        libusb_exit(ctx);
        throw;
    }
}

SanbotUsbManager::~SanbotUsbManager() {
    try {
        stopListener();
    } catch (...) {
        // Explicit stopListener() reports listener failures to the caller.
    }
    {
        lock_guard<mutex> lock(mtx);
        running = false;
    }
    cv.notify_all();
    queueEmptyCv.notify_all();
    if (worker.joinable()) worker.join();
    lock_guard<mutex> lock(usbMtx);
    closeDevice(bottom);
    closeDevice(head);
    libusb_exit(ctx);
}

void SanbotUsbManager::send(const sanbot::BuiltCommand& command, Target target) {
    int destination;
    if (command.hasRouteTag()) {
        if (command.bytes.empty() || command.bytes.back() != *command.routeTag)
            throw invalid_argument("command route tag does not match its frame");
        validateRoute(command.bytes);
        destination = WHAT_SEND_TO_POINT;
    } else {
        switch (target) {
            case Target::Head: destination = WHAT_SEND_TO_HEAD; break;
            case Target::Bottom: destination = WHAT_SEND_TO_BOTTOM; break;
            case Target::Both: destination = sendToBoth; break;
            default:
                throw invalid_argument(command.canonicalName +
                    " has no database route tag. Pass --target head, bottom, or both.");
        }
    }
    auto completion = make_shared<promise<void>>();
    auto result = completion->get_future();
    enqueueMessage(destination, command.bytes, std::move(completion));
    result.get();
}

void SanbotUsbManager::sendToHead(const vector<unsigned char>& frame) {
    enqueueMessage(WHAT_SEND_TO_HEAD, frame);
}

void SanbotUsbManager::sendToBottom(const vector<unsigned char>& frame) {
    enqueueMessage(WHAT_SEND_TO_BOTTOM, frame);
}

void SanbotUsbManager::sendToPoint(const vector<unsigned char>& routedFrameWithTag) {
    validateRoute(routedFrameWithTag);
    enqueueMessage(WHAT_SEND_TO_POINT, routedFrameWithTag);
}

void SanbotUsbManager::enqueueMessage(int what, const vector<unsigned char>& data,
                                      shared_ptr<promise<void>> completion) {
    if (data.empty() || data.size() > static_cast<size_t>(numeric_limits<int>::max()))
        throw invalid_argument("invalid USB frame size");
    lock_guard<mutex> lock(mtx);
    msgQueue.push(Message{what, data, std::move(completion)});
    cv.notify_one();
}

bool SanbotUsbManager::takeControl() {
    lock_guard<mutex> lock(usbMtx);
    openDevice(head, PID_HEAD);
    openDevice(bottom, PID_BOTTOM);
    return (head.handle && head.outEp != 0) || (bottom.handle && bottom.outEp != 0);
}

void SanbotUsbManager::setListener(UsbListener callback) {
    lock_guard<mutex> lock(listenerMtx);
    listener = std::move(callback);
}

void SanbotUsbManager::startListener() {
    if (listenerWorker.joinable()) return;
    listening = true;
    try {
        listenerWorker = thread(&SanbotUsbManager::listenLoop, this);
    } catch (...) {
        listening = false;
        throw;
    }
}

void SanbotUsbManager::stopListener() {
    if (listenerWorker.get_id() == this_thread::get_id())
        throw logic_error("stopListener must run outside the listener callback");
    listening = false;
    if (listenerWorker.joinable()) listenerWorker.join();
    if (auto error = exchange(listenerError, nullptr)) rethrow_exception(error);
}

void SanbotUsbManager::sendLoop() {
    while (true) {
        Message msg;
        {
            unique_lock<mutex> lock(mtx);
            cv.wait(lock, [&] { return !msgQueue.empty() || !running; });
            if (msgQueue.empty() && !running) break;
            if (msgQueue.empty()) continue;
            msg = std::move(msgQueue.front());
            msgQueue.pop();
            activeMessages++;
        }

        try {
            switch (msg.what) {
            case WHAT_SEND_TO_HEAD:
                sendBufferTo(head, PID_HEAD, msg.data);
                break;
            case WHAT_SEND_TO_BOTTOM:
                sendBufferTo(bottom, PID_BOTTOM, msg.data);
                break;
            case WHAT_SEND_TO_POINT:
                handlePointMessage(msg.data);
                break;
            case sendToBoth:
                sendToBothEndpoints(msg.data);
                break;
            default:
                break;
            }
            if (msg.completion) msg.completion->set_value();
        } catch (...) {
            if (msg.completion) {
                msg.completion->set_exception(current_exception());
            } else {
                lock_guard<mutex> lock(mtx);
                if (!sendError) sendError = current_exception();
            }
        }

        {
            lock_guard<mutex> lock(mtx);
            if (activeMessages > 0) activeMessages--;
            if (msgQueue.empty() && activeMessages == 0) notifyIdle();
        }
    }
}

void SanbotUsbManager::handlePointMessage(const vector<unsigned char>& buffers) {
    if (buffers.size() < 2) return;
    unsigned char tag = buffers.back();
    vector<unsigned char> temp(buffers.begin(), buffers.end() - 1);

    switch (tag) {
        case 0x01:
            sendBufferTo(head, PID_HEAD, temp);
            break;
        case 0x02:
            sendBufferTo(bottom, PID_BOTTOM, temp);
            break;
        case 0x03:
            sendToBothEndpoints(temp);
            break;
        default:
            break;
    }
}

void SanbotUsbManager::sendToBothEndpoints(const vector<unsigned char>& frame) {
    exception_ptr headError;
    try {
        sendBufferTo(head, PID_HEAD, frame);
    } catch (...) {
        headError = current_exception();
    }
    sendBufferTo(bottom, PID_BOTTOM, frame);
    if (headError) rethrow_exception(headError);
}

void SanbotUsbManager::sendBufferTo(EndpointSet& dev, uint16_t pid, const vector<unsigned char>& buf) {
    if (buf.empty()) return;

    lock_guard<mutex> lock(usbMtx);
    if (!dev.handle || dev.outEp == 0) {
        openDevice(dev, pid);
    }

    if (!dev.handle || dev.outEp == 0) {
        dev.failCount++;
        if (dev.failCount % 10 == 0) {
            closeDevice(dev);
            openDevice(dev, pid);
        }
        throw runtime_error(pid == PID_HEAD ? "Sanbot head USB endpoint unavailable" :
                                              "Sanbot bottom USB endpoint unavailable");
    }

    int transferred = 0;
    int r = libusb_bulk_transfer(
        dev.handle,
        dev.outEp,
        const_cast<unsigned char*>(buf.data()),
        (int)buf.size(),
        &transferred,
        1000
    );

    if (r < 0 || transferred != static_cast<int>(buf.size())) {
        dev.failCount++;
        if (dev.failCount % 10 == 0) {
            closeDevice(dev);
            openDevice(dev, pid);
        }
        throw runtime_error(string(pid == PID_HEAD ? "Sanbot head USB send: " :
                                                     "Sanbot bottom USB send: ") +
                            (r < 0 ? libusb_error_name(r) : "short transfer"));
    } else {
        dev.failCount = 0;
    }
}

void SanbotUsbManager::listenLoop() try {
    while (listening) {
        vector<unsigned char> headData, bottomData;
        {
            lock_guard<mutex> lock(usbMtx);
            headData = pollEndpoint(head, PID_HEAD);
            bottomData = pollEndpoint(bottom, PID_BOTTOM);
        }
        if (headData.empty() && bottomData.empty()) {
            this_thread::sleep_for(chrono::milliseconds(5));
            continue;
        }
        UsbListener callback;
        {
            lock_guard<mutex> lock(listenerMtx);
            callback = listener;
        }
        if (callback) {
            if (!headData.empty()) callback(PID_HEAD, headData);
            if (!bottomData.empty()) callback(PID_BOTTOM, bottomData);
        }
    }
} catch (...) {
    listenerError = current_exception();
    listening = false;
}

vector<unsigned char> SanbotUsbManager::pollEndpoint(EndpointSet& dev, uint16_t pid) {
    if (!dev.handle || dev.inEp == 0) {
        openDevice(dev, pid);
    }
    if (!dev.handle || dev.inEp == 0) {
        return {};
    }

    vector<unsigned char> buf(512);
    int transferred = 0;
    int r = libusb_bulk_transfer(
        dev.handle,
        dev.inEp,
        buf.data(),
        static_cast<int>(buf.size()),
        &transferred,
        25
    );

    if (r == LIBUSB_ERROR_TIMEOUT) {
        return {};
    }

    if (r < 0) {
        dev.failCount++;
        if (dev.failCount % 10 == 0) {
            closeDevice(dev);
            openDevice(dev, pid);
        }
        return {};
    }

    dev.failCount = 0;
    buf.resize(static_cast<size_t>(transferred));

    return buf;
}

void SanbotUsbManager::openDevice(EndpointSet& dev, uint16_t pid) {
    closeDevice(dev);

    libusb_device** list = nullptr;
    ssize_t cnt = libusb_get_device_list(ctx, &list);
    if (cnt < 0) return;

    for (ssize_t i = 0; i < cnt; ++i) {
        libusb_device* device = list[i];
        libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(device, &desc) != 0) continue;
        if (desc.idVendor != VID || desc.idProduct != pid) continue;

        libusb_device_handle* handle = nullptr;
        if (libusb_open(device, &handle) != 0 || !handle) continue;

        const bool autoDetach = libusb_set_auto_detach_kernel_driver(handle, 1) == 0;

        libusb_config_descriptor* config = nullptr;
        if (libusb_get_active_config_descriptor(device, &config) != 0) {
            libusb_close(handle);
            continue;
        }

        bool found = false;
        for (uint8_t ifnum = 0; ifnum < config->bNumInterfaces && !found; ++ifnum) {
            const libusb_interface& iface = config->interface[ifnum];
            for (int alt = 0; alt < iface.num_altsetting && !found; ++alt) {
                const libusb_interface_descriptor& ifdesc = iface.altsetting[alt];
                uint8_t outEp = 0;
                uint8_t inEp = 0;
                for (uint8_t e = 0; e < ifdesc.bNumEndpoints; ++e) {
                    const libusb_endpoint_descriptor& ep = ifdesc.endpoint[e];
                    if ((ep.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) == LIBUSB_TRANSFER_TYPE_BULK) {
                        if (ep.bEndpointAddress & LIBUSB_ENDPOINT_IN) {
                            inEp = ep.bEndpointAddress;
                        } else {
                            outEp = ep.bEndpointAddress;
                        }
                    }
                }
                if (outEp != 0) {
                    bool detachedDriver = false;
                    if (claimInterface(handle, ifdesc.bInterfaceNumber, autoDetach, detachedDriver)) {
                        if (ifdesc.bAlternateSetting != 0 &&
                            libusb_set_interface_alt_setting(handle, ifdesc.bInterfaceNumber,
                                                             ifdesc.bAlternateSetting) != 0) {
                            libusb_release_interface(handle, ifdesc.bInterfaceNumber);
                            if (detachedDriver)
                                libusb_attach_kernel_driver(handle, ifdesc.bInterfaceNumber);
                            continue;
                        }
                        dev.handle = handle;
                        dev.outEp = outEp;
                        dev.inEp = inEp;
                        dev.iface = ifdesc.bInterfaceNumber;
                        dev.detachedDriver = detachedDriver;
                        dev.failCount = 0;
                        libusb_clear_halt(handle, outEp);
                        if (inEp != 0) libusb_clear_halt(handle, inEp);
                        found = true;
                    }
                }
            }
        }

        libusb_free_config_descriptor(config);

        if (!found) {
            libusb_close(handle);
        } else {
            break;
        }
    }

    libusb_free_device_list(list, 1);
}

bool SanbotUsbManager::claimInterface(libusb_device_handle* handle, int iface,
                                     bool autoDetach, bool& detachedDriver) {
    detachedDriver = !autoDetach && libusb_kernel_driver_active(handle, iface) == 1 &&
                     libusb_detach_kernel_driver(handle, iface) == 0;
    if (libusb_claim_interface(handle, iface) == 0) return true;
    if (detachedDriver) libusb_attach_kernel_driver(handle, iface);
    return false;
}

void SanbotUsbManager::closeDevice(EndpointSet& dev) {
    if (dev.handle) {
        if (dev.iface >= 0) {
            libusb_release_interface(dev.handle, dev.iface);
            if (dev.detachedDriver) libusb_attach_kernel_driver(dev.handle, dev.iface);
        }
        libusb_close(dev.handle);
    }
    dev.handle = nullptr;
    dev.outEp = 0;
    dev.inEp = 0;
    dev.iface = -1;
    dev.detachedDriver = false;
    dev.failCount = 0;
}

void SanbotUsbManager::notifyIdle() {
    queueEmptyCv.notify_all();
}

void SanbotUsbManager::waitForPendingSends() {
    unique_lock<mutex> lock(mtx);
    queueEmptyCv.wait(lock, [&] { return msgQueue.empty() && activeMessages == 0; });
    if (auto error = exchange(sendError, nullptr)) rethrow_exception(error);
}
