/*
 * Common FPS for PS5
 * Copyright (C) 2026 porhe911
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

namespace common_fps::ps5 {

enum class StableInjectionMode : std::uint8_t {
    StartRendererThread,
    ExerciseStagerWithoutThread,
};

inline constexpr int kPthreadCreateSkippedRc = -778;

enum class StableInjectionFailure : std::uint8_t {
    None,
    InvalidRequest,
    ReadAuth,
    SetAuth,
    Attach,
    ResolvePthreadCreate,
    LoadRenderer,
    PayloadArgs,
    StagerSize,
    MapStager,
    ProtectStager,
    CopyStager,
    MapBootstrap,
    CopyBootstrap,
    RunBootstrap,
    ReadBootstrap,
    CreateThread,
    Detach,
    RestoreAuth,
};

constexpr bool stable_injection_retry_safe(
    StableInjectionFailure failure) noexcept {
    return failure == StableInjectionFailure::Attach ||
           failure == StableInjectionFailure::ResolvePthreadCreate;
}

constexpr const char* stable_injection_failure_name(
    StableInjectionFailure failure) noexcept {
    switch (failure) {
    case StableInjectionFailure::None: return "none";
    case StableInjectionFailure::InvalidRequest: return "invalid-request";
    case StableInjectionFailure::ReadAuth: return "read-auth";
    case StableInjectionFailure::SetAuth: return "set-auth";
    case StableInjectionFailure::Attach: return "attach";
    case StableInjectionFailure::ResolvePthreadCreate: return "resolve-pthread-create";
    case StableInjectionFailure::LoadRenderer: return "load-renderer";
    case StableInjectionFailure::PayloadArgs: return "payload-args";
    case StableInjectionFailure::StagerSize: return "stager-size";
    case StableInjectionFailure::MapStager: return "map-stager";
    case StableInjectionFailure::ProtectStager: return "protect-stager";
    case StableInjectionFailure::CopyStager: return "copy-stager";
    case StableInjectionFailure::MapBootstrap: return "map-bootstrap";
    case StableInjectionFailure::CopyBootstrap: return "copy-bootstrap";
    case StableInjectionFailure::RunBootstrap: return "run-bootstrap";
    case StableInjectionFailure::ReadBootstrap: return "read-bootstrap";
    case StableInjectionFailure::CreateThread: return "create-thread";
    case StableInjectionFailure::Detach: return "detach";
    case StableInjectionFailure::RestoreAuth: return "restore-auth";
    }
    return "unknown";
}

struct StableInjectionResult {
    StableInjectionFailure failure = StableInjectionFailure::InvalidRequest;
    int attach_errno = 0;
    bool auth_changed = false;
    bool auth_restored = false;
    bool attached = false;
    bool pthread_create_resolved = false;
    bool elf_loaded = false;
    bool payload_args_ready = false;
    bool remote_stager_ready = false;
    bool remote_functions_ready = false;
    bool target_stack_preserved = false;
    bool bootstrap_started = false;
    bool thread_start_requested = false;
    bool pthread_create_ok = false;
    bool detached = false;
    bool trace_continue_seen = false;
    bool trace_stop_seen = false;
    int pthread_create_rc = -1;
    unsigned imports_resolved = 0;
    unsigned imports_unresolved = 0;
    const char* first_unresolved = nullptr;
};

constexpr bool stable_injection_retry_safe(
    const StableInjectionResult& result) noexcept {
    if (!stable_injection_retry_safe(result.failure) ||
        !result.auth_restored) {
        return false;
    }
    if (result.failure == StableInjectionFailure::Attach)
        return !result.attached;
    return result.attached && result.detached &&
           !result.pthread_create_resolved;
}

/*
 * Reconstruct the hardware-proven v0.28b loader contract:
 *
 *   debugger auth -> one PT_ATTACH -> ELF map -> full payload args
 *   -> remote pthread_create -> PT_DETACH(0) -> restore original auth
 *
 * The controller never replaces a live ShellUI thread with the payload entry.
 */
[[nodiscard]] StableInjectionResult inject_shellui_stable(
    pid_t shellui_pid,
    const std::uint8_t* renderer_elf,
    std::size_t renderer_size,
    StableInjectionMode mode =
        StableInjectionMode::StartRendererThread) noexcept;

} // namespace common_fps::ps5
