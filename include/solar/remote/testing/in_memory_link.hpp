#pragma once

#if !defined(__ZEPHYR__)
#error "solar::remote::testing::InMemoryLink is a Zephyr-native test link"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "solar/kernel/spinlock.hpp"
#include "solar/remote/link.hpp"

namespace solar::remote::testing
{

template <typename Derived, std::size_t RxCapacity, std::size_t TxCapacity> class InMemoryLink
{
    static_assert(RxCapacity > 0 && TxCapacity > 0);

  public:
 [[nodiscard]] static Result<void, LinkError> open(LinkEventSink sink)
    {
        auto guard = lock_.acquire();
        if (opened_) {
            return fail<LinkError>({.status = solar::Status::Already});
        }
        sink_ = sink;
        opened_ = true;
        connected_ = false;
        rx_occupied_ = false;
        tx_occupied_ = false;
        return {};
    }

 static void close()
    {
        auto guard = lock_.acquire();
        opened_ = false;
        connected_ = false;
        rx_occupied_ = false;
        tx_occupied_ = false;
        sink_ = {};
    }

    [[nodiscard]] static Result<std::span<const std::byte>, LinkError>
 rx_bytes(LeaseHandle lease)
    {
        auto guard = lock_.acquire();
        if (!opened_ || !rx_occupied_ || lease != rx_handle_) {
            return fail<LinkError>({.status = solar::Status::NotFound});
        }
        return std::span<const std::byte>{rx_storage_.data(), rx_size_};
    }

 static void release_rx(LeaseHandle lease)
    {
        auto guard = lock_.acquire();
        if (rx_occupied_ && lease == rx_handle_) {
            rx_occupied_ = false;
            rx_size_ = 0;
        }
    }

    [[nodiscard]] static Result<TxDisposition, LinkError>
 try_transmit(TxLease lease)
    {
        LinkEventSink sink;
        {
            auto guard = lock_.acquire();
            if (!opened_ || !connected_) {
                return fail<LinkError>({.status = solar::Status::NotReady});
            }
            if (tx_occupied_) {
                return TxDisposition::Busy;
            }
            if (lease.bytes().size() > tx_storage_.size()) {
                return fail<LinkError>({.status = solar::Status::MessageTooLarge});
            }
            std::memcpy(tx_storage_.data(), lease.bytes().data(), lease.bytes().size());
            tx_size_ = lease.bytes().size();
            tx_handle_ = lease.handle();
            tx_occupied_ = true;
            sink = sink_;
        }
        sink.notify(LinkEvent{.kind = LinkEventKind::TxComplete,
                              .lease = lease.handle(),
                              .size = static_cast<std::uint32_t>(lease.bytes().size())});
        return TxDisposition::Accepted;
    }

 [[nodiscard]] static Result<void, LinkError> connect()
    {
        LinkEventSink sink;
        {
            auto guard = lock_.acquire();
            if (!opened_) {
                return fail<LinkError>({.status = Status::NotReady});
            }
            if (connected_) {
                return fail<LinkError>({.status = Status::Already});
            }
            connected_ = true;
            sink = sink_;
        }
        sink.notify(LinkEvent{.kind = LinkEventKind::Connected});
        return {};
    }

 static void disconnect()
    {
        LinkEventSink sink;
        bool notify{};
        {
            auto guard = lock_.acquire();
            notify = opened_ && connected_;
            connected_ = false;
            rx_occupied_ = false;
            tx_occupied_ = false;
            sink = sink_;
        }
        if (notify) {
            sink.notify(LinkEvent{.kind = LinkEventKind::Disconnected});
        }
    }

    [[nodiscard]] static Result<LeaseHandle, LinkError>
 inject(std::span<const std::byte> bytes)
    {
        LinkEventSink sink;
        LeaseHandle handle;
        {
            auto guard = lock_.acquire();
            if (!opened_ || !connected_) {
                return fail<LinkError>({.status = solar::Status::NotReady});
            }
            if (rx_occupied_) {
                return fail<LinkError>({.status = solar::Status::Busy});
            }
            if (bytes.size() > rx_storage_.size()) {
                return fail<LinkError>({.status = solar::Status::MessageTooLarge});
            }
            std::memcpy(rx_storage_.data(), bytes.data(), bytes.size());
            rx_size_ = bytes.size();
            rx_handle_ = LeaseHandle{.slot = 0, .generation = ++rx_generation_};
            rx_occupied_ = true;
            sink = sink_;
            handle = rx_handle_;
        }
        sink.notify(LinkEvent{.kind = LinkEventKind::RxReady,
                              .lease = handle,
                              .size = static_cast<std::uint32_t>(bytes.size())});
        return handle;
    }

    [[nodiscard]] static Result<std::size_t, LinkError>
 take_transmitted(std::span<std::byte> destination)
    {
        auto guard = lock_.acquire();
        if (!tx_occupied_) {
            return fail<LinkError>({.status = solar::Status::Empty});
        }
        if (destination.size() < tx_size_) {
            return fail<LinkError>({.status = solar::Status::NoSpace});
        }
        std::memcpy(destination.data(), tx_storage_.data(), tx_size_);
        const auto size = tx_size_;
        tx_occupied_ = false;
        tx_size_ = 0;
        return size;
    }

 [[nodiscard]] static bool opened()
    {
        auto guard = lock_.acquire();
        return opened_;
    }

  private:
    inline static kernel::SpinLock lock_{};
    inline static LinkEventSink sink_{};
    inline static std::array<std::byte, RxCapacity> rx_storage_{};
    inline static std::array<std::byte, TxCapacity> tx_storage_{};
    inline static LeaseHandle rx_handle_{};
    inline static LeaseHandle tx_handle_{};
    inline static std::size_t rx_size_{};
    inline static std::size_t tx_size_{};
    inline static std::uint16_t rx_generation_{};
    inline static bool opened_{};
    inline static bool connected_{};
    inline static bool rx_occupied_{};
    inline static bool tx_occupied_{};
};

} // namespace solar::remote::testing
