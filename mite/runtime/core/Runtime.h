/**
 * Owns the LibJS VM, realm and application lifetime. Embedding hooks run on the VM owner
 * thread; teardown disconnects native callbacks before releasing JavaScript state.
 */

#pragma once

#include <LibJS/Runtime/Completion.h>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace JS {
class VM;
class Realm;
}

namespace Mite {
class ModuleLoader;
class EventLoop;

// Hooks run on the VM's owner thread. initialize sees the installed Mite globals
// and an active realm before the entry module executes. drive owns the external
// loop until application work ends; it must pump EventLoop and return its status.
// shutdown disconnects host callbacks while the realm and loader are still alive,
// including after a partially failed initialize. No callbacks may outlive run().
struct HostHooks {
    std::function<JS::ThrowCompletionOr<void>(JS::VM&, JS::Realm&, ModuleLoader&, EventLoop&)>
        initialize;
    std::function<int(EventLoop&)> drive;
    std::function<void()> shutdown;
    bool terminate_pending_work_on_stop { false };
    // Process-global OS handlers require explicit, coordinated host ownership.
    bool allow_process_signals { false };
    // Only the standalone launcher opts in to ambient proxy startup settings.
    bool use_proxy_environment { false };
    // An explicit host status wins over process.exitCode and pending entry TLA.
    std::optional<int> exit_code;
    // Called on this VM owner thread; no value may escape into another heap.
    std::function<void(JS::Value)> exception;
};

// Parsed, native-only inputs for one VM owner. Workers bypass CLI/process-global
// startup entirely and create/destroy the complete session on their own thread.
struct OwnerSession {
    enum class Input { File, EvalAuto, EvalCommonJS, EvalModule };

    std::filesystem::path entry_path;
    std::string source;
    std::vector<std::string> argv;
    std::vector<std::string> exec_argv;
    std::vector<std::string> require_preloads;
    std::vector<std::string> import_preloads;
    std::string dns_result_order;
    std::unordered_map<std::string, std::string> environment;
    Input input { Input::File };
    bool print_completion {};
    // Explicit owner-session capability; exec_argv is reported metadata, not parsed code.
    bool expose_gc {};
    bool fork_child {};
    bool use_env_proxy {};
    bool global_module_search { true };
    bool require_module { true };
    bool worker {};
};

int run_owner_session(OwnerSession const&, HostHooks const& = {});

// Hosts provide UTF-8 argument bytes; native Windows CLI conversion is at wmain.
int run(int argc, char** argv, HostHooks const& = {});
}
