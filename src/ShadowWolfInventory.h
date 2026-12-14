// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstdint>
#include <limits>

namespace ShadowWolf::Companion {
    // Single design value for Phase 4. Future collection level can supply it.
    inline constexpr float kInitialCarryCapacity = 50.0f;
    class InventoryWeight final {
    public:
        void Add(float unitWeight, std::int32_t count) noexcept {
            if (count <= 0) return;
            if (!std::isfinite(unitWeight) || unitWeight < 0.0f) {
                valid_ = false;
                return;
            }
            total_ += static_cast<double>(unitWeight) * count;
        }
        void Invalidate() noexcept { valid_ = false; }
        double PreciseValue() const noexcept {
            if (!valid_ || !std::isfinite(total_) || total_ > (std::numeric_limits<float>::max)()) return -1.0;
            return total_;
        }
        float Value() const noexcept { return static_cast<float>(PreciseValue()); }
    private:
        double total_ = 0.0;
        bool valid_ = true;
    };
    // Reject the whole requested stack rather than changing the native quantity.
    // Tiny tolerance only compensates for binary representation of item weights.
    enum class DepositDecision { allow, overweight, invalid };
    inline DepositDecision CheckDeposit(double current, float unitWeight, std::int32_t count,
        double capacity = kInitialCarryCapacity) noexcept {
        if (!std::isfinite(current) || current < 0 || !std::isfinite(unitWeight) || unitWeight < 0 ||
            !std::isfinite(capacity) || capacity < 0 || count <= 0) return DepositDecision::invalid;
        const double after = current + static_cast<double>(unitWeight) * count;
        return after <= capacity + 0.00001 ? DepositDecision::allow : DepositDecision::overweight;
    }
    // Reserve room for an already dispatched native collection, without
    // inserting a dummy item or altering the displayed carry capacity.
    inline DepositDecision CheckDepositWithReserve(double current,float unitWeight,std::int32_t count,
        double capacity,double reservedWeight) noexcept {
        if(!std::isfinite(current)||current<0||!std::isfinite(reservedWeight)||reservedWeight<0)
            return DepositDecision::invalid;
        return CheckDeposit(current+reservedWeight,unitWeight,count,capacity);
    }
}
