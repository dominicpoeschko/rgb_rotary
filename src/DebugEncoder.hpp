#pragma once
// DEBUG ONLY: finding out why one detent counts twice. Wraps the encoder's edge callback and
// records what each EIC interrupt saw; main() drains the record into the log, so nothing is
// formatted inside the ISR.

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

template<typename Clock, typename PinA, typename PinB, typename Encoder_>
struct DebugEncoder : Encoder_ {
    using Encoder_::cnt;

    struct Edge {
        bool          a{};
        bool          b{};
        std::uint32_t sinceLastUs{};   ///< what the acceleration curve is looked up with
        std::int32_t  added{};         ///< what this one edge did to cnt
        std::uint32_t cnt{};
    };

    static inline std::array<Edge, 32>       edges{};
    static inline std::atomic<std::uint32_t> written{};
    static inline std::uint32_t              read_{};

    static void edgeCallback() {
        auto const pins  = apply(read(PinA{}, PinB{}));
        auto const since = std::chrono::duration_cast<std::chrono::microseconds>(
          Clock::now() - Encoder_::lastTime);
        auto const before = cnt.load(std::memory_order_relaxed);

        Encoder_::Base::edgeCallback();

        auto const after        = cnt.load(std::memory_order_relaxed);
        auto const w            = written.load(std::memory_order_relaxed);
        edges[w % edges.size()] = Edge{.a           = Kvasir::Register::get<0>(pins),
                                       .b           = Kvasir::Register::get<1>(pins),
                                       .sinceLastUs = static_cast<std::uint32_t>(since.count()),
                                       .added       = static_cast<std::int32_t>(after - before),
                                       .cnt         = after};
        written.store(w + 1, std::memory_order_relaxed);
    }

    /// Call from the main loop: f(Edge const&) for every edge since the last call.
    static void drain(auto&& f) {
        auto const w = written.load(std::memory_order_relaxed);
        if(w - read_ > edges.size()) { read_ = w - static_cast<std::uint32_t>(edges.size()); }
        while(read_ != w) { f(edges[read_++ % edges.size()]); }
    }

    // the encoder's EXTINT line, with the recording callback
    using SubIsrs = typename Encoder_::template EicLineWith<&edgeCallback>::SubIsrs;
};
