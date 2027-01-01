/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../third_party/overlay-loader/stable_shellui_injector.hpp"

#include <cassert>
#include <cstring>

using common_fps::ps5::StableInjectionFailure;
using common_fps::ps5::StableInjectionResult;
using common_fps::ps5::stable_injection_failure_name;
using common_fps::ps5::stable_injection_retry_safe;

int main() {
    StableInjectionResult result{};
    result.failure = StableInjectionFailure::Attach;
    result.auth_restored = true;
    assert(stable_injection_retry_safe(result));
    result.auth_restored = false;
    assert(!stable_injection_retry_safe(result));

    result = {};
    result.failure = StableInjectionFailure::ResolvePthreadCreate;
    result.attached = true;
    result.detached = true;
    result.auth_restored = true;
    assert(stable_injection_retry_safe(result));
    result.detached = false;
    assert(!stable_injection_retry_safe(result));
    result.detached = true;
    result.pthread_create_resolved = true;
    assert(!stable_injection_retry_safe(result));

    result.failure = StableInjectionFailure::LoadRenderer;
    assert(!stable_injection_retry_safe(result));
    result.failure = StableInjectionFailure::CreateThread;
    assert(!stable_injection_retry_safe(result));
    assert(std::strcmp(
               stable_injection_failure_name(
                   StableInjectionFailure::ResolvePthreadCreate),
               "resolve-pthread-create") == 0);
    return 0;
}
