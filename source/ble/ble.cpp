#include "ble.h"

#include "await.h"

#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace um::ble {
namespace {

namespace wdb = winrt::Windows::Devices::Bluetooth;
namespace adv = winrt::Windows::Devices::Bluetooth::Advertisement;
namespace gatt = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
namespace streams = winrt::Windows::Storage::Streams;
namespace enumeration = winrt::Windows::Devices::Enumeration;

winrt::guid service_uuid() { return wdb::BluetoothUuidHelper::FromShortId(0xFFE0); }
winrt::guid notify_uuid() { return wdb::BluetoothUuidHelper::FromShortId(0xFFE1); }

std::wstring scan_error_text(wdb::BluetoothError error) {
    switch (error) {
        case wdb::BluetoothError::RadioNotAvailable:
            return L"Bluetooth is turned off or no Bluetooth adapter is available.";
        case wdb::BluetoothError::DisabledByPolicy:
        case wdb::BluetoothError::DisabledByUser:
            return L"Bluetooth access is disabled in Windows settings.";
        case wdb::BluetoothError::NotSupported:
            return L"This Bluetooth adapter does not support Bluetooth LE scanning.";
        default:
            return L"Bluetooth scanning stopped (error " + std::to_wstring(static_cast<int>(error)) + L").";
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Scanner
// ---------------------------------------------------------------------------

struct Scanner::Impl {
    // Shared with the WinRT handlers so a late event cannot reach a dead owner.
    struct Shared {
        std::mutex mutex;
        FoundHandler found;
        FailedHandler failed;
    };

    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    adv::BluetoothLEAdvertisementWatcher watcher{nullptr};
    winrt::event_token received_token{};
    winrt::event_token stopped_token{};
    enumeration::DeviceWatcher connected_watcher{nullptr};
    winrt::event_token added_token{};
    winrt::event_token updated_token{};
};

Scanner::Scanner(FoundHandler found, FailedHandler failed) : impl_(std::make_unique<Impl>()) {
    impl_->shared->found = std::move(found);
    impl_->shared->failed = std::move(failed);
    auto shared = impl_->shared;
    try {
        adv::BluetoothLEAdvertisementWatcher watcher;
        watcher.ScanningMode(adv::BluetoothLEScanningMode::Active);
        impl_->received_token = watcher.Received([shared](auto&&, adv::BluetoothLEAdvertisementReceivedEventArgs const& e) {
            try {
                Advertisement a;
                a.address = e.BluetoothAddress();
                a.random_address = e.BluetoothAddressType() == wdb::BluetoothAddressType::Random;
                a.name = e.Advertisement().LocalName().c_str();
                a.rssi = e.RawSignalStrengthInDBm();
                for (const winrt::guid& uuid : e.Advertisement().ServiceUuids()) {
                    if (uuid == service_uuid()) a.has_meter_service = true;
                }
                std::scoped_lock lock(shared->mutex);
                if (shared->found) shared->found(a);
            } catch (const winrt::hresult_error&) {
                // A malformed advertisement is simply ignored.
            }
        });
        impl_->stopped_token = watcher.Stopped([shared](auto&&, adv::BluetoothLEAdvertisementWatcherStoppedEventArgs const& e) {
            if (e.Error() == wdb::BluetoothError::Success) return;
            std::scoped_lock lock(shared->mutex);
            if (shared->failed) shared->failed(scan_error_text(e.Error()));
        });
        watcher.Start();
        impl_->watcher = watcher;

        // Connected devices do not advertise, so ask Windows for them.
        auto connected = enumeration::DeviceInformation::CreateWatcher(
            wdb::BluetoothLEDevice::GetDeviceSelectorFromConnectionStatus(wdb::BluetoothConnectionStatus::Connected),
            nullptr, enumeration::DeviceInformationKind::AssociationEndpoint);
        impl_->added_token = connected.Added([shared](auto&&, enumeration::DeviceInformation const& info) {
            try {
                const auto device = wdb::BluetoothLEDevice::FromIdAsync(info.Id()).get();
                if (!device) return;
                Advertisement a;
                a.address = device.BluetoothAddress();
                a.random_address = device.BluetoothAddressType() == wdb::BluetoothAddressType::Random;
                a.name = device.Name().c_str();
                a.connected = true;
                const auto services =
                    device.GetGattServicesForUuidAsync(service_uuid(), wdb::BluetoothCacheMode::Cached).get();
                a.has_meter_service = services.Status() == gatt::GattCommunicationStatus::Success &&
                                      services.Services().Size() > 0;
                std::scoped_lock lock(shared->mutex);
                if (shared->found) shared->found(a);
            } catch (const winrt::hresult_error&) {
                // The device went away while we looked at it.
            }
        });
        // Without an Updated handler the watcher does not report later additions.
        impl_->updated_token = connected.Updated([](auto&&, auto&&) {});
        connected.Start();
        impl_->connected_watcher = connected;
    } catch (const winrt::hresult_error& e) {
        if (shared->failed) shared->failed(L"Could not start Bluetooth scanning: " + std::wstring(e.message()));
    }
}

Scanner::~Scanner() {
    {
        std::scoped_lock lock(impl_->shared->mutex);
        impl_->shared->found = nullptr;
        impl_->shared->failed = nullptr;
    }
    try {
        if (impl_->connected_watcher) {
            impl_->connected_watcher.Added(impl_->added_token);
            impl_->connected_watcher.Updated(impl_->updated_token);
            impl_->connected_watcher.Stop();
        }
    } catch (const winrt::hresult_error&) {
    }
    if (!impl_->watcher) return;
    try {
        impl_->watcher.Received(impl_->received_token);
        impl_->watcher.Stopped(impl_->stopped_token);
        impl_->watcher.Stop();
    } catch (const winrt::hresult_error&) {
    }
}

// ---------------------------------------------------------------------------
// Client
//
// A single worker thread owns every GATT object and executes requests in order.
// ---------------------------------------------------------------------------

struct Client::Impl {
    enum class Kind { Connect, Disconnect, Send, LinkLost, Quit };
    struct Request {
        Kind kind;
        std::uint64_t address = 0;
        bool random_address = false;
        std::vector<std::uint8_t> packet;
        unsigned generation = 0;
    };
    struct Failure {
        std::wstring text;
    };

    ClientEvents events;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Request> queue;
    std::atomic<bool> cancel{false};
    // Bumped whenever a connection is torn down; stale events are ignored.
    std::atomic<unsigned> generation{0};

    // Worker-thread state.
    wdb::BluetoothLEDevice device{nullptr};
    gatt::GattSession session{nullptr};
    gatt::GattDeviceService service{nullptr};
    gatt::GattCharacteristic characteristic{nullptr};
    winrt::event_token value_token{};
    winrt::event_token status_token{};

    std::thread thread;

    void post(Request request) {
        {
            std::scoped_lock lock(mutex);
            queue.push_back(std::move(request));
        }
        wake.notify_one();
    }

    // Blocks on a WinRT operation, but stays cancellable and never hangs forever.
    template <typename Async>
    auto wait(Async const& operation) {
        try {
            return await_result(operation, cancel, std::chrono::seconds(20));
        } catch (const TimedOut&) {
            throw Failure{L"The meter did not answer. Make sure it is powered, in range and not connected to another app."};
        }
    }

    static void check(gatt::GattCommunicationStatus status, const wchar_t* step) {
        if (status == gatt::GattCommunicationStatus::Success) return;
        if (status == gatt::GattCommunicationStatus::AccessDenied) {
            throw Failure{
                L"Another program is using the meter. Disconnect it there (for example close the web app's "
                L"browser tab), then try again."};
        }
        const wchar_t* reason = status == gatt::GattCommunicationStatus::Unreachable ? L"device unreachable"
                                                                                    : L"protocol error";
        throw Failure{std::wstring(step) + L": " + reason + L"."};
    }

    void open(const Request& request) {
        const auto address_type = request.random_address ? wdb::BluetoothAddressType::Random
                                                         : wdb::BluetoothAddressType::Public;
        device = wait(wdb::BluetoothLEDevice::FromBluetoothAddressAsync(request.address, address_type));
        if (!device) throw Failure{L"The device is no longer available. Scan again."};

        const unsigned current = generation;
        session = wait(gatt::GattSession::FromDeviceIdAsync(device.BluetoothDeviceId()));
        if (session && session.CanMaintainConnection()) session.MaintainConnection(true);

        const auto services = wait(device.GetGattServicesForUuidAsync(service_uuid(), wdb::BluetoothCacheMode::Uncached));
        check(services.Status(), L"Could not read the meter's services");
        if (services.Services().Size() == 0) throw Failure{L"This device has no meter service (FFE0)."};
        service = services.Services().GetAt(0);

        const auto characteristics =
            wait(service.GetCharacteristicsForUuidAsync(notify_uuid(), wdb::BluetoothCacheMode::Uncached));
        check(characteristics.Status(), L"Could not read the meter's characteristics");
        if (characteristics.Characteristics().Size() == 0) throw Failure{L"This device has no data characteristic (FFE1)."};
        characteristic = characteristics.Characteristics().GetAt(0);

        // The handler runs on a WinRT thread and only touches `events` and `generation`.
        value_token = characteristic.ValueChanged([this, current](auto&&, gatt::GattValueChangedEventArgs const& e) {
            if (current != generation) return;
            const streams::IBuffer buffer = e.CharacteristicValue();
            std::vector<std::uint8_t> bytes(buffer.data(), buffer.data() + buffer.Length());
            if (events.data) events.data(std::move(bytes));
        });

        check(wait(characteristic.WriteClientCharacteristicConfigurationDescriptorAsync(
                  gatt::GattClientCharacteristicConfigurationDescriptorValue::Notify)),
              L"Could not start notifications");

        // Watch the link only from here on. Reconnecting shortly after a
        // disconnect, Windows first drops the old link and then opens a new one
        // during the steps above; that drop must not end this connection.
        status_token = device.ConnectionStatusChanged([this, current](wdb::BluetoothLEDevice const& d, auto&&) {
            if (d.ConnectionStatus() == wdb::BluetoothConnectionStatus::Disconnected) {
                post({.kind = Kind::LinkLost, .generation = current});
            }
        });

        if (device.ConnectionStatus() == wdb::BluetoothConnectionStatus::Disconnected) {
            throw Failure{L"The meter disconnected."};
        }
    }

    // Releases everything. Errors are ignored: the link may already be dead.
    void close() {
        ++generation;
        const auto quietly = [](auto&& action) {
            try {
                action();
            } catch (const winrt::hresult_error&) {
            }
        };
        if (characteristic) {
            if (device && device.ConnectionStatus() == wdb::BluetoothConnectionStatus::Connected) {
                quietly([&] {
                    characteristic
                        .WriteClientCharacteristicConfigurationDescriptorAsync(
                            gatt::GattClientCharacteristicConfigurationDescriptorValue::None)
                        .wait_for(std::chrono::seconds(2));
                });
            }
            quietly([&] { characteristic.ValueChanged(value_token); });
            characteristic = nullptr;
        }
        if (service) {
            quietly([&] { service.Close(); });
            service = nullptr;
        }
        if (session) {
            quietly([&] { session.Close(); });
            session = nullptr;
        }
        if (device) {
            quietly([&] { device.ConnectionStatusChanged(status_token); });
            quietly([&] { device.Close(); });
            device = nullptr;
        }
    }

    void write(const std::vector<std::uint8_t>& packet) {
        if (!characteristic) return;
        streams::DataWriter writer;
        writer.WriteBytes(winrt::array_view<const std::uint8_t>(packet.data(), packet.data() + packet.size()));
        const bool without_response =
            (characteristic.CharacteristicProperties() & gatt::GattCharacteristicProperties::WriteWithoutResponse) !=
            gatt::GattCharacteristicProperties::None;
        const auto option = without_response ? gatt::GattWriteOption::WriteWithoutResponse
                                             : gatt::GattWriteOption::WriteWithResponse;
        check(wait(characteristic.WriteValueAsync(writer.DetachBuffer(), option)), L"Could not send the command");
    }

    void run() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        for (;;) {
            Request request{Kind::Quit};
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return !queue.empty(); });
                request = std::move(queue.front());
                queue.pop_front();
            }

            std::wstring error;
            bool cancelled = false;
            try {
                switch (request.kind) {
                    case Kind::Connect:
                        close();
                        open(request);
                        if (events.connected) events.connected();
                        break;
                    case Kind::Send:
                        write(request.packet);
                        break;
                    case Kind::Disconnect:
                        cancel = false;
                        close();
                        if (events.disconnected) events.disconnected({});
                        break;
                    case Kind::LinkLost:
                        if (request.generation != generation) break;
                        close();
                        if (events.disconnected) events.disconnected(L"The meter disconnected.");
                        break;
                    case Kind::Quit:
                        break;
                }
            } catch (const Cancelled&) {
                cancelled = true;  // the queued Disconnect or Quit finishes the job
            } catch (const Failure& f) {
                error = f.text;
            } catch (const winrt::hresult_error& e) {
                error = L"Bluetooth error: " + std::wstring(e.message());
            }
            if (request.kind == Kind::Quit) break;

            if (!cancelled && !error.empty()) {
                close();
                if (events.disconnected) events.disconnected(error);
            }
        }
        close();
        winrt::uninit_apartment();
    }
};

Client::Client(ClientEvents events) : impl_(std::make_unique<Impl>()) {
    impl_->events = std::move(events);
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

Client::~Client() {
    impl_->cancel = true;
    impl_->post({.kind = Impl::Kind::Quit});
    impl_->thread.join();
}

void Client::connect(std::uint64_t address, bool random_address) {
    impl_->cancel = false;
    impl_->post({.kind = Impl::Kind::Connect, .address = address, .random_address = random_address});
}

void Client::disconnect() {
    impl_->cancel = true;
    impl_->post({.kind = Impl::Kind::Disconnect});
}

void Client::send(std::vector<std::uint8_t> packet) {
    impl_->post({.kind = Impl::Kind::Send, .packet = std::move(packet)});
}

}  // namespace um::ble
