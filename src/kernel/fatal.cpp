#include <atomic>
#include <limits>

#include <solar/kernel/fatal.hpp>

namespace solar::kernel
{

namespace
{

constexpr unsigned int no_fatal_reason = std::numeric_limits<unsigned int>::max();

std::atomic<unsigned int> latched_native_reason{no_fatal_reason};
std::atomic<int> requested_status{to_errno(Status::Error)};
std::atomic<std::uintptr_t> latched_program_counter{0};
std::atomic<std::uintptr_t> latched_link_register{0};
std::atomic<FatalObserver> fatal_observer{nullptr};

static_assert(std::atomic<unsigned int>::is_always_lock_free);
static_assert(std::atomic<int>::is_always_lock_free);
static_assert(std::atomic<std::uintptr_t>::is_always_lock_free);
static_assert(std::atomic<FatalObserver>::is_always_lock_free,
              "SOLAR_DIAGNOSTIC_FATAL_OBSERVER_NOT_LOCK_FREE");

} // namespace

namespace detail
{
void latch_fatal(unsigned int native_reason, const arch_esf* esf)
{
    latched_native_reason.store(native_reason, std::memory_order_release);
#if defined(CONFIG_CPU_CORTEX_M)
    const auto program_counter = esf != nullptr ? static_cast<std::uintptr_t>(esf->basic.pc) : 0U;
    const auto link_register = esf != nullptr ? static_cast<std::uintptr_t>(esf->basic.lr) : 0U;
#else
    const auto program_counter = std::uintptr_t{0};
    const auto link_register = std::uintptr_t{0};
#endif
    latched_program_counter.store(program_counter, std::memory_order_release);
    latched_link_register.store(link_register, std::memory_order_release);
    if (const auto observer = fatal_observer.load(std::memory_order_acquire); observer != nullptr) {
        const FatalError error{
            .reason = normalize_fatal_reason(native_reason),
            .native_reason = native_reason,
            .trigger_status = static_cast<Status>(requested_status.load(std::memory_order_acquire)),
            .program_counter = program_counter,
            .link_register = link_register,
        };
        observer(error);
    }
}

} // namespace detail

Result<void> install_fatal_observer(FatalObserver observer)
{
    if (observer == nullptr) {
        return fail<Error>({.status = Status::Invalid});
    }
    FatalObserver expected = nullptr;
    if (fatal_observer.compare_exchange_strong(expected, observer, std::memory_order_acq_rel)) {
        return {};
    }
    return fail<Error>({.status = expected == observer ? Status::Already : Status::Busy});
}

Result<FatalError> fatal_reason()
{
    const auto native = latched_native_reason.load(std::memory_order_acquire);
    if (native == no_fatal_reason) {
        return fail<solar::Error>({.status = solar::Status::NotReady});
    }
    return FatalError{
        .reason = normalize_fatal_reason(native),
        .native_reason = native,
        .trigger_status = static_cast<Status>(requested_status.load(std::memory_order_acquire)),
        .program_counter = latched_program_counter.load(std::memory_order_acquire),
        .link_register = latched_link_register.load(std::memory_order_acquire),
    };
}

namespace detail
{

void latch_requested_panic(Status status)
{
    requested_status.store(to_errno(status), std::memory_order_release);
}

} // namespace detail

} // namespace solar::kernel

extern "C" void k_sys_fatal_error_handler(unsigned int reason, const arch_esf* esf)
{
    solar::kernel::detail::latch_fatal(reason, esf);
#if defined(SOLAR_FATAL_BRIDGE_TEST_RECOVERY)
    // Zephyr permits an application fatal handler to return from a kernel
    // oops, aborting only the faulting thread. Production builds never define
    // this controlled-test hook.
    if (reason == K_ERR_KERNEL_OOPS) {
        return;
    }
#endif
    k_fatal_halt(reason);
}
