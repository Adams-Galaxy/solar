#pragma once

#if !defined(__ZEPHYR__)
#error "solar::remote::testing::FakeDmaLink is a Zephyr-native test link"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "solar/kernel/spinlock.hpp"
#include "solar/remote/link.hpp"

namespace solar::remote::testing
{

template <typename Derived, std::size_t RxCapacity, std::size_t TxCapacity> class FakeDmaLink
{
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
        tx_active_ = false;
        wire_occupied_ = false;
        return {};
    }

 static void close()
    {
        auto guard = lock_.acquire();
        opened_ = false;
        connected_ = false;
        rx_occupied_ = false;
        tx_active_ = false;
        wire_occupied_ = false;
        sink_ = {};
    }

    [[nodiscard]] static Result<std::span<const std::byte>, LinkError>
 rx_bytes(LeaseHandle lease)
    {
        auto guard = lock_.acquire();
        if (!rx_occupied_ || lease != rx_handle_) {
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
        auto guard = lock_.acquire();
        if (!opened_ || !connected_) {
            return fail<LinkError>({.status = solar::Status::NotReady});
        }
        if (tx_active_ || wire_occupied_) {
            return TxDisposition::Busy;
        }
        if (lease.bytes().size() > wire_storage_.size()) {
            return fail<LinkError>({.status = solar::Status::MessageTooLarge});
        }
        tx_bytes_ = lease.bytes();
        tx_handle_ = lease.handle();
        tx_offset_ = 0;
        wire_size_ = 0;
        tx_active_ = true;
        return TxDisposition::Accepted;
    }

    [[nodiscard]] static Result<std::size_t, LinkError>
 advance_tx(std::size_t maximum)
    {
        LinkEventSink sink;
        LinkEvent completion;
        std::size_t copied{};
        bool notify{};
        {
            auto guard = lock_.acquire();
            if (!tx_active_) {
                return fail<LinkError>({.status = solar::Status::Empty});
            }
            copied = std::min(maximum, tx_bytes_.size() - tx_offset_);
            std::memcpy(wire_storage_.data() + wire_size_, tx_bytes_.data() + tx_offset_, copied);
            tx_offset_ += copied;
            wire_size_ += copied;
            if (tx_offset_ == tx_bytes_.size()) {
                tx_active_ = false;
                wire_occupied_ = true;
                sink = sink_;
                completion = LinkEvent{.kind = LinkEventKind::TxComplete,
                                       .lease = tx_handle_,
                                       .size = static_cast<std::uint32_t>(wire_size_)};
                notify = true;
            }
        }
        if (notify) {
            sink.notify(completion);
        }
        return copied;
    }

    [[nodiscard]] static Result<std::size_t, LinkError>
 take_transmitted(std::span<std::byte> destination)
    {
        auto guard = lock_.acquire();
        if (!wire_occupied_) {
            return fail<LinkError>({.status = solar::Status::Empty});
        }
        if (destination.size() < wire_size_) {
            return fail<LinkError>({.status = solar::Status::NoSpace});
        }
        std::memcpy(destination.data(), wire_storage_.data(), wire_size_);
        const auto size = wire_size_;
        wire_size_ = 0;
        wire_occupied_ = false;
        return size;
    }

 [[nodiscard]] static Result<void, LinkError> connect()
    {
        LinkEventSink sink;
        {
            auto guard = lock_.acquire();
            if (!opened_) {
                return fail<LinkError>({.status = Status::NotReady});
            }
            connected_ = true;
            sink = sink_;
        }
        sink.notify(LinkEvent{.kind = LinkEventKind::Connected});
        return {};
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

  private:
    inline static kernel::SpinLock lock_{};
    inline static LinkEventSink sink_{};
    inline static std::array<std::byte, RxCapacity> rx_storage_{};
    inline static std::array<std::byte, TxCapacity> wire_storage_{};
    inline static std::span<const std::byte> tx_bytes_{};
    inline static LeaseHandle rx_handle_{};
    inline static LeaseHandle tx_handle_{};
    inline static std::size_t rx_size_{};
    inline static std::size_t tx_offset_{};
    inline static std::size_t wire_size_{};
    inline static std::uint16_t rx_generation_{};
    inline static bool opened_{};
    inline static bool connected_{};
    inline static bool rx_occupied_{};
    inline static bool tx_active_{};
    inline static bool wire_occupied_{};
};

} // namespace solar::remote::testing
