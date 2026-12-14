/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Edge. All rights reserved.                            *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_USER_SIGNIN_UTIL_H_
#define XENIA_KERNEL_XAM_USER_SIGNIN_UTIL_H_

#include <cstdint>

#include "xenia/kernel/xam/xam.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

// Deterministic Xbox Live online XUID (0x0009............) derived from an
// offline profile XUID via 64-bit SplitMix64 hashing when live_signin is
// enabled in memory without rewriting the profile's Account file on disk.
// Mixes all 64 bits (including the random_u16 in bits 47..32 from
// GenerateXuid()) into the valid 31-bit online range [1, 0x7FFFFFFF].
inline constexpr uint64_t DeriveOfflineLiveXuid(uint64_t offline_xuid) {
  uint64_t z = offline_xuid + 0x9E3779B97F4A7C15ULL;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  z = z ^ (z >> 31);
  const uint64_t low = z & 0x7FFFFFFFULL;
  return (0x9ULL << 48) | (low ? low : 1ULL);
}

inline constexpr int32_t kNetworkModeXboxLive = 2;

// Enables Xbox Live sign-in in memory (with deterministic 0x0009... online XUID
// and Gold tier) whenever the title quirk `live_signin` is set OR the user
// explicitly enabled Xbox Live (Netplay) mode, without mutating on-disk Account
// files.
inline constexpr bool ResolveEffectiveLiveSignin(bool live_signin_cvar,
                                                 bool network_enabled,
                                                 int32_t network_mode) {
  return live_signin_cvar ||
         (network_enabled && network_mode == kNetworkModeXboxLive);
}

inline bool ResolveAccountLiveEnabled(const X_XAMACCOUNTINFO& account,
                                      bool live_signin_override) {
  return account.IsLiveEnabled() || live_signin_override;
}

inline uint64_t ResolveAccountOnlineXuid(uint64_t offline_xuid,
                                         const X_XAMACCOUNTINFO& account,
                                         bool live_signin_override) {
  if (!ResolveAccountLiveEnabled(account, live_signin_override)) {
    return 0;
  }
  const uint64_t stored = account.GetOnlineXUID();
  return stored ? stored : DeriveOfflineLiveXuid(offline_xuid);
}

inline uint32_t ResolveAccountSubscriptionTier(const X_XAMACCOUNTINFO& account,
                                               bool live_signin_override) {
  const auto tier = account.GetSubscriptionTier();
  if (tier == X_XAMACCOUNTINFO::AccountSubscriptionTier::kSubscriptionTierNone &&
      ResolveAccountLiveEnabled(account, live_signin_override)) {
    return static_cast<uint32_t>(
        X_XAMACCOUNTINFO::AccountSubscriptionTier::kSubscriptionTierGold);
  }
  return static_cast<uint32_t>(tier);
}

inline uint32_t ResolveAccountCachedFlags(const X_XAMACCOUNTINFO& account,
                                          bool live_signin_override) {
  uint32_t flags = account.GetCachedFlags();
  if (ResolveAccountLiveEnabled(account, live_signin_override) &&
      account.GetSubscriptionTier() ==
          X_XAMACCOUNTINFO::AccountSubscriptionTier::kSubscriptionTierNone) {
    flags |= (static_cast<uint32_t>(
                  X_XAMACCOUNTINFO::AccountSubscriptionTier::
                      kSubscriptionTierGold)
              << 20) &
             X_XAMACCOUNTINFO::AccountUserFlags::kSubscriptionTierMask;
  }
  return flags;
}

inline uint32_t ResolveAccountReservedFlags(const X_XAMACCOUNTINFO& account,
                                            bool live_signin_override) {
  return account.GetReservedFlags() |
         (ResolveAccountLiveEnabled(account, live_signin_override)
              ? X_XAMACCOUNTINFO::AccountReservedFlags::kLiveEnabled
              : 0u);
}

inline uint32_t ResolveAccountUserFlags(const X_XAMACCOUNTINFO& account,
                                        bool live_signin_override) {
  return ResolveAccountCachedFlags(account, live_signin_override) |
         ResolveAccountReservedFlags(account, live_signin_override);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_USER_SIGNIN_UTIL_H_
