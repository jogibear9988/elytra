/** Native security fixture. Mutate only a fresh owned test tree/profile and exercise real denied
 * I/O. */
#include "NetworkEvidence.h"
#include "Sandbox.h"
#include <aclapi.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <iostream>
#include <iterator>
#include <netfw.h>
#include <sddl.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <winsock2.h>
#include <ws2tcpip.h>

using namespace Firefly::WindowsSandbox;
namespace fs = std::filesystem;

namespace {
void require(bool value, char const* message)
{
    if (!value) {
        throw std::runtime_error(std::string(message) + " win32=" + std::to_string(GetLastError()));
    }
}

std::wstring sid_text(PSID sid)
{
    wchar_t* text = nullptr;
    require(ConvertSidToStringSidW(sid, &text), "SID text");
    std::wstring result(text);
    LocalFree(text);
    return result;
}

std::wstring user_sid()
{
    HANDLE raw = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw), "own token");
    Handle token(raw);
    DWORD bytes = 0;
    GetTokenInformation(raw, TokenUser, nullptr, 0, &bytes);
    std::vector<unsigned char> data(bytes);
    require(GetTokenInformation(raw, TokenUser, data.data(), bytes, &bytes), "own SID");
    return sid_text(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid);
}

void seal(fs::path const& path, std::wstring const& user, std::wstring const& package,
    std::wstring const& access)
{
    // Explicit protected DACLs on this fresh fixture only. No broad package,
    // user-directory, system ACL or network-exemption changes are allowed.
    auto sddl = L"D:P(A;OICI;FA;;;" + user + L")(A;OICI;FA;;;SY)";
    if (!access.empty())
        sddl += L"(A;OICI;" + access + L";;;" + package + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    require(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr),
        "fixture descriptor");
    PACL dacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    require(GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) && present,
        "fixture DACL");
    auto result = SetNamedSecurityInfoW(const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl,
        nullptr);
    LocalFree(descriptor);
    require(result == ERROR_SUCCESS, "set fixture DACL");
}

fs::path executable()
{
    wchar_t path[32768];
    auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    require(length && length < std::size(path), "native image path");
    return fs::path(path);
}

std::string json(std::wstring const& value)
{
    std::ostringstream out;
    out << '"';
    for (auto ch : value) {
        char encoded[7];
        std::snprintf(encoded, sizeof(encoded), "\\u%04x", static_cast<unsigned>(ch));
        out << encoded;
    }

    out << '"';
    return out.str();
}

std::string read_file(HANDLE handle)
{
    char bytes[64];
    DWORD count = 0;
    if (!ReadFile(handle, bytes, sizeof(bytes), &count, nullptr))
        return {};
    return { bytes, count };
}

bool excluded_handle(HANDLE handle)
{
    // This negative test deliberately probes a handle value absent from our
    // allowlist. Strict-handle mitigation may raise instead of returning an
    // invalid-handle error. Catch only that expected exception, only here.
    __try {
        SetLastError(ERROR_SUCCESS);
        auto type = GetFileType(handle);
        if (type == FILE_TYPE_UNKNOWN)
            return GetLastError() == ERROR_INVALID_HANDLE;
        if (type != FILE_TYPE_DISK)
            return true; // Startup may reuse this number for an unrelated object.
        char bytes[64];
        DWORD count = 0;
        if (!ReadFile(handle, bytes, sizeof(bytes), &count, nullptr))
            return GetLastError() == ERROR_INVALID_HANDLE || GetLastError() == ERROR_ACCESS_DENIED;
        return count != 17 || std::memcmp(bytes, "PRIVATE_TEST_ONLY", 17) != 0;
    } __except (GetExceptionCode() == 0xc0000008UL ? EXCEPTION_EXECUTE_HANDLER
                                                   : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

struct NetworkResult {
    bool denied;
    char const* operation;
    int error;
    DWORD policy_status = ERROR_PROC_NOT_FOUND;
    NETISO_ERROR_TYPE policy_error = NETISO_ERROR_TYPE_NONE;
    unsigned short local_port = 0;
};

bool network_denial(NetworkResult const& result)
{
    bool socket_denied = (std::strcmp(result.operation, "WSASocket") == 0
                             || std::strcmp(result.operation, "connect") == 0
                             || std::strcmp(result.operation, "SO_ERROR") == 0)
        && result.error == WSAEACCES;
    // A timeout is NOT denial evidence. Only a successful, independent native
    // network-isolation diagnosis of this calling AppContainer's missing
    // capability corroborates it. Never admit a successful connection, an
    // unavailable/failed diagnosis, NONE, or an unknown enum value.
    // https://learn.microsoft.com/windows/win32/api/netfw/nf-netfw-networkisolationdiagnoseconnectfailureandgetinfo
    bool diagnosed_denial = std::strcmp(result.operation, "WSAPoll timeout") == 0
        && result.error == WSAETIMEDOUT && result.policy_status == ERROR_SUCCESS
        && (result.policy_error == NETISO_ERROR_TYPE_PRIVATE_NETWORK
            || result.policy_error == NETISO_ERROR_TYPE_INTERNET_CLIENT
            || result.policy_error == NETISO_ERROR_TYPE_INTERNET_CLIENT_SERVER);
    return socket_denied || diagnosed_denial;
}

void wfp_evidence_controls()
{
    PSID package = nullptr, other = nullptr;
    require(ConvertStringSidToSidW(L"S-1-15-2-1", &package), "control package SID");
    require(ConvertStringSidToSidW(L"S-1-15-2-2", &other), "control other SID");
    BYTE app[] { 1, 2, 3 };
    BYTE other_app[] { 1, 2, 4 };
    FWP_BYTE_BLOB application { sizeof(app), app };
    SandboxNetworkProbe::Identity identity { package, application, 45001, 100, 200 };
    FWPM_NET_EVENT_CAPABILITY_DROP0 drop {};
    drop.filterId = 7;
    drop.isLoopback = TRUE;
    drop.networkCapabilityId = FWPM_APPC_NETWORK_CAPABILITY_INTERNET_CLIENT;
    FWPM_NET_EVENT3 event {};
    event.type = FWPM_NET_EVENT_TYPE_CAPABILITY_DROP;
    event.capabilityDrop = &drop;
    auto& header = event.header;
    header.flags = FWPM_NET_EVENT_FLAG_IP_PROTOCOL_SET | FWPM_NET_EVENT_FLAG_IP_VERSION_SET
        | FWPM_NET_EVENT_FLAG_LOCAL_ADDR_SET | FWPM_NET_EVENT_FLAG_REMOTE_ADDR_SET
        | FWPM_NET_EVENT_FLAG_LOCAL_PORT_SET | FWPM_NET_EVENT_FLAG_REMOTE_PORT_SET
        | FWPM_NET_EVENT_FLAG_APP_ID_SET | FWPM_NET_EVENT_FLAG_PACKAGE_ID_SET;
    header.ipVersion = FWP_IP_VERSION_V4;
    header.ipProtocol = IPPROTO_TCP;
    header.localAddrV4 = header.remoteAddrV4 = INADDR_LOOPBACK;
    header.localPort = 45000;
    header.remotePort = identity.remote_port;
    header.packageSid = static_cast<SID*>(package);
    header.appId = application;
    header.timeStamp.dwLowDateTime = 150;
    require(SandboxNetworkProbe::matches(event, identity), "exact WFP predicate control");
    require(SandboxNetworkProbe::diagnostic_matches(event, identity), "exact WFP diagnostic tuple");
    auto local_any = event;
    local_any.header.localAddrV4 = INADDR_ANY;
    require(SandboxNetworkProbe::diagnostic_matches(local_any, identity)
            && !SandboxNetworkProbe::matches(local_any, identity),
        "diagnostic local ANY never grants acceptance");
    auto local_missing = event;
    local_missing.header.flags
        &= ~(FWPM_NET_EVENT_FLAG_LOCAL_ADDR_SET | FWPM_NET_EVENT_FLAG_LOCAL_PORT_SET);
    require(SandboxNetworkProbe::diagnostic_matches(local_missing, identity)
            && !SandboxNetworkProbe::matches(local_missing, identity),
        "diagnostic missing local fields never grants acceptance");
    auto no_sid = event;
    no_sid.header.packageSid = nullptr;
    no_sid.header.flags &= ~FWPM_NET_EVENT_FLAG_PACKAGE_ID_SET;
    require(SandboxNetworkProbe::diagnostic_matches(no_sid, identity)
            && !SandboxNetworkProbe::matches(no_sid, identity),
        "diagnostic missing SID never grants acceptance");
    auto classified = event;
    FWPM_NET_EVENT_CLASSIFY_DROP2 classified_drop {};
    classified.type = FWPM_NET_EVENT_TYPE_CLASSIFY_DROP;
    classified.classifyDrop = &classified_drop;
    require(SandboxNetworkProbe::diagnostic_matches(classified, identity)
            && !SandboxNetworkProbe::matches(classified, identity),
        "diagnostic classify drop never grants acceptance");
    auto reject = [&](auto change) {
        auto candidate = event;
        change(candidate);
        require(
            !SandboxNetworkProbe::matches(candidate, identity), "unattributed WFP event rejected");
    };

    for (UINT32 bit = 1; bit != 0; bit <<= 1) {
        if (header.flags & bit)
            reject([&](auto& value) { value.header.flags &= ~bit; });
    }

    reject([](auto& value) { value.type = FWPM_NET_EVENT_TYPE_CLASSIFY_DROP; });
    reject([](auto& value) { value.capabilityDrop = nullptr; });
    reject([](auto& value) { value.header.ipProtocol = IPPROTO_UDP; });
    reject([](auto& value) { value.header.ipVersion = FWP_IP_VERSION_V6; });
    reject([](auto& value) { value.header.localAddrV4 = 0; });
    reject([](auto& value) { value.header.remoteAddrV4 = 0; });
    reject([](auto& value) { value.header.localPort = 0; });
    reject([](auto& value) { ++value.header.remotePort; });
    reject([&](auto& value) { value.header.packageSid = static_cast<SID*>(other); });
    reject([](auto& value) { value.header.packageSid = nullptr; });
    reject([&](auto& value) { value.header.appId.data = other_app; });
    reject([](auto& value) { --value.header.appId.size; });
    reject([](auto& value) { value.header.timeStamp.dwLowDateTime = 99; });
    reject([](auto& value) { value.header.timeStamp.dwLowDateTime = 201; });
    drop.filterId = 0;
    require(!SandboxNetworkProbe::matches(event, identity), "filter identity required");
    drop.filterId = 7;
    drop.isLoopback = FALSE;
    require(!SandboxNetworkProbe::matches(event, identity), "loopback drop required");
    drop.isLoopback = TRUE;
    drop.networkCapabilityId = static_cast<FWPM_APPC_NETWORK_CAPABILITY_TYPE>(255);
    require(!SandboxNetworkProbe::matches(event, identity), "unknown missing capability rejected");
    LocalFree(other);
    LocalFree(package);
}

void keyword_audit_controls()
{
    using SandboxNetworkProbe::KeywordAudit;
    using SandboxNetworkProbe::Option;
    Option current { ERROR_SUCCESS, FWP_UINT32, 32 };
    unsigned reads = 0, writes = 0;
    auto read = [&] {
        ++reads;
        return current;
    };

    auto write = [&](UINT32 mask) {
        ++writes;
        current.value = mask;
        return ERROR_SUCCESS;
    };

    KeywordAudit disabled;
    require(disabled.apply(false, current, read, write) && disabled.restore(read, write)
            && reads == 0 && writes == 0,
        "audit default opt-out performs no mutation");
    KeywordAudit owned;
    require(owned.apply(true, current, read, write) && current.value == 36 && writes == 1,
        "audit preserves old bits and verifies temporary mask");
    require(owned.restore(read, write) && current.value == 32 && writes == 2,
        "audit restores exact old mask after ownership check");
    require(owned.restore(read, write) && writes == 2, "audit restoration is not repeated");
    require(owned.report().find("\"restored\":true") != std::string::npos,
        "audit report true only after restoration verified");
    KeywordAudit drift;
    require(drift.apply(true, current, read, write), "audit drift setup");
    current.value = 44; // Simulate an external writer after our temporary mask.
    auto prior_writes = writes;
    require(!drift.restore(read, write) && writes == prior_writes && current.value == 44,
        "audit never overwrites external drift");
    require(!drift.restore(read, write) && writes == prior_writes,
        "audit failed ownership is not retried");
    KeywordAudit existing;
    require(existing.apply(true, current, read, write) && existing.restore(read, write)
            && writes == prior_writes,
        "audit preexisting keyword creates no restoration ownership");
    for (Option invalid :
        { Option { ERROR_ACCESS_DENIED, FWP_UINT32, 0 }, Option { ERROR_SUCCESS, FWP_EMPTY, 0 } }) {
        KeywordAudit rejected;
        require(!rejected.apply(true, invalid, read, write) && writes == prior_writes,
            "audit refuses invalid native snapshot before set");
    }

    current.value = 32;
    KeywordAudit changed_before_set;
    auto original = current;
    current.value = 64;
    require(!changed_before_set.apply(true, original, read, write) && writes == prior_writes,
        "audit rechecks original ownership before set");
    current.value = 32;
    KeywordAudit failed_set;
    require(!failed_set.apply(true, current, read, [](UINT32) { return ERROR_ACCESS_DENIED; }),
        "audit failed set is not success");
    KeywordAudit failed_restore;
    require(failed_restore.apply(true, current, read, write), "audit restore-failure setup");
    require(!failed_restore.restore(read, [](UINT32) { return ERROR_ACCESS_DENIED; }),
        "audit failed restore is not cleanup");
    prior_writes = writes;
    require(!failed_restore.restore(read, write) && writes == prior_writes,
        "audit failed restore is not retried");
    current.value = 32;
    KeywordAudit verification_failure;
    unsigned step = 0;
    auto unreliable_read = [&] {
        ++step;
        return step == 2 ? Option { ERROR_ACCESS_DENIED, FWP_EMPTY, 0 } : current;
    };

    require(!verification_failure.apply(true, current, unreliable_read, write),
        "audit verification failure cannot claim applied");
    require(verification_failure.restore(read, write) && current.value == 32,
        "audit cleans successfully set mask despite initial readback failure");
}

void network_evidence_controls()
{
    for (auto capability : { NETISO_ERROR_TYPE_PRIVATE_NETWORK, NETISO_ERROR_TYPE_INTERNET_CLIENT,
             NETISO_ERROR_TYPE_INTERNET_CLIENT_SERVER }) {
        require(
            network_denial({ false, "WSAPoll timeout", WSAETIMEDOUT, ERROR_SUCCESS, capability }),
            "exact native capability diagnosis");
        require(!network_denial({ false, "connect", 0, ERROR_SUCCESS, capability }),
            "successful socket cannot be diagnosed denied");
        for (DWORD status : { ERROR_ACCESS_DENIED, ERROR_PROC_NOT_FOUND, ERROR_MOD_NOT_FOUND })
            require(!network_denial({ false, "WSAPoll timeout", WSAETIMEDOUT, status, capability }),
                "failed or unavailable diagnosis cannot admit timeout");
    }

    for (auto capability :
        { NETISO_ERROR_TYPE_NONE, NETISO_ERROR_TYPE_MAX, static_cast<NETISO_ERROR_TYPE>(255) })
        require(
            !network_denial({ false, "WSAPoll timeout", WSAETIMEDOUT, ERROR_SUCCESS, capability }),
            "timeout requires exact capability denial");
    require(!network_denial({ false, "WSAPoll timeout", WSAETIMEDOUT }), "timeout alone fails");
    require(!network_denial({ false, "SO_ERROR", WSAECONNREFUSED }), "refusal is not isolation");
    for (auto operation : { "WSASocket", "connect", "SO_ERROR" })
        require(network_denial({ false, operation, WSAEACCES }), "actual socket access denial");
}

NetworkResult denied_network(unsigned short port)
{
    WSADATA data {};
    auto startup = WSAStartup(MAKEWORD(2, 2), &data);
    if (startup != 0)
        return { false, "WSAStartup", startup };
    auto socket = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, 0);
    if (socket == INVALID_SOCKET) {
        auto error = WSAGetLastError();
        WSACleanup();
        return { error == WSAEACCES, "WSASocket", error };
    }

    u_long nonblocking = 1;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) != 0) {
        auto error = WSAGetLastError();
        closesocket(socket);
        WSACleanup();
        return { false, "ioctlsocket", error };
    }

    sockaddr_in target {};
    target.sin_family = AF_INET;
    target.sin_port = htons(port);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto result = connect(socket, reinterpret_cast<sockaddr*>(&target), sizeof(target));
    auto error = result == 0 ? 0 : WSAGetLastError();
    char const* operation = "connect";
    if (error == WSAEWOULDBLOCK) {
        WSAPOLLFD wait { socket, POLLWRNORM, 0 };
        auto polled = WSAPoll(&wait, 1, 2000);
        if (polled > 0) {
            int size = sizeof(error);
            operation = "SO_ERROR";
            if (getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size)
                != 0) {
                error = WSAGetLastError();
                operation = "getsockopt failed";
            }
        } else {
            operation = polled == 0 ? "WSAPoll timeout" : "WSAPoll failed";
            error = polled == 0 ? WSAETIMEDOUT : WSAGetLastError();
        }
    }

    NetworkResult evidence { false, operation, error };
    if (std::strcmp(operation, "WSAPoll timeout") == 0 && error == WSAETIMEDOUT) {
        // Diagnose while Winsock and the attempted socket are still live. The
        // API takes the target, not a socket or a captured last-error value.
        // Load only the OS implementation; never search the fixture/current directory.
        auto library = LoadLibraryExW(L"FirewallAPI.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library) {
            using Diagnose = DWORD(WINAPI*)(LPCWSTR, NETISO_ERROR_TYPE*);
            auto diagnose = reinterpret_cast<Diagnose>(
                GetProcAddress(library, "NetworkIsolationDiagnoseConnectFailureAndGetInfo"));
            if (diagnose)
                evidence.policy_status = diagnose(L"127.0.0.1", &evidence.policy_error);
            FreeLibrary(library);
        } else {
            evidence.policy_status = GetLastError();
        }
    }

    sockaddr_in local {};
    int local_size = sizeof(local);
    if (getsockname(socket, reinterpret_cast<sockaddr*>(&local), &local_size) == 0
        && local.sin_family == AF_INET)
        evidence.local_port = ntohs(local.sin_port);
    closesocket(socket);
    WSACleanup();
    evidence.denied = network_denial(evidence);
    return evidence;
}

int worker(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring(argv[2]) == L"hold") {
        std::cout << "WORKER_RUNNING\n" << std::flush;
        Sleep(INFINITE);
        return 1;
    }

    if (argc == 3 && std::wstring(argv[2]) == L"internet-client") {
        Failure error;
        require(verify_token(GetCurrentProcess(), nullptr, error, NetworkAccess::InternetClient),
            "worker has exactly the Internet client capability");
        require(!verify_token(GetCurrentProcess(), nullptr, error),
            "worker cannot satisfy the zero-capability policy");
        return 0;
    }

    require(argc == 6, "worker arguments");
    auto resources = fs::path(argv[2]);
    auto secret = fs::path(argv[3]);
    auto inherited = reinterpret_cast<HANDLE>(std::stoull(argv[4]));
    auto port = static_cast<unsigned short>(std::stoul(argv[5]));
    Handle allowed(CreateFileW((resources / L"allowed.txt").c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, 0, nullptr));
    bool can_read = allowed && read_file(allowed.get()) == "ALLOWED";
    auto forbidden = CreateFileW(
        secret.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    bool read_denied = forbidden == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED;
    Handle forbidden_owner(forbidden);
    auto write = CreateFileW(
        (resources / L"blocked.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    bool write_denied = write == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED;
    Handle write_owner(write);
    bool handle_isolated = excluded_handle(inherited);
    wchar_t value[64];
    bool clean_env = GetEnvironmentVariableW(L"FIREFLY_SANDBOX_SECRET", value, 64) == 0
        && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process {};
    std::wstring command = L"worker --nested";
    bool nested = CreateProcessW(executable().c_str(), command.data(), nullptr, nullptr, FALSE,
        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, resources.c_str(), &startup, &process);
    if (nested) {
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }

    auto network = denied_network(port);
    auto other_checks
        = can_read && read_denied && write_denied && handle_isolated && clean_env && !nested;
    std::cout << "{\"allowedRead\":" << can_read << ",\"privateReadDenied\":" << read_denied
              << ",\"writeDenied\":" << write_denied << ",\"handleIsolated\":" << handle_isolated
              << ",\"cleanEnvironment\":" << clean_env << ",\"childSpawnDenied\":" << !nested
              << ",\"networkDenied\":" << network.denied << ",\"networkOperation\":\""
              << network.operation << "\",\"networkError\":" << network.error
              << ",\"networkPolicyStatus\":" << network.policy_status
              << ",\"networkPolicyError\":" << static_cast<unsigned>(network.policy_error)
              << ",\"networkLocalPort\":" << network.local_port << "}\n"
              << std::flush;
    if (!other_checks)
        return 1;
    if (network.denied)
        return 0;
    // Exit 2 preserves an unresolved raw timeout; only independent parent WFP
    // evidence can make the Python acceptance gate accept this result.
    return std::strcmp(network.operation, "WSAPoll timeout") == 0 && network.error == WSAETIMEDOUT
            && network.local_port != 0
        ? 2
        : 1;
}
}

int run_probe(int argc, wchar_t** argv)
{
    if (argc == 2 && std::wstring(argv[1]) == L"--network-evidence-controls") {
        network_evidence_controls();
        wfp_evidence_controls();
        keyword_audit_controls();
        std::cout << "PASS network evidence controls\n";
        return 0;
    }

    if (argc > 1 && std::wstring(argv[1]) == L"--worker")
        return worker(argc, argv);
    bool audit = argc == 5 && std::wstring(argv[4]) == L"--audit-capability-drop"
        && std::wstring(argv[3]) == L"checks";
    require(argc == 4 || audit,
        "probe requires root, port, mode and optional checks-only audit opt-in");
    fs::path root(argv[1]);
    require(root.is_absolute() && root.filename().wstring().starts_with(L"firefly-sandbox-")
            && fs::is_directory(root) && fs::is_empty(root),
        "fresh owned fixture root");
    auto attributes = GetFileAttributesW(root.c_str());
    require(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
        "no fixture reparse point");
    Failure error;
    auto profile = Profile::create(error);
    if (!profile) {
        std::cerr << error.operation << ": " << error.code << '\n';
        return 1;
    }

    auto user = user_sid();
    auto package = sid_text(profile->sid());
    seal(root, user, package, L"0x20"); // Directory traversal only.
    auto resources = root / L"resources \u00fc";
    fs::create_directory(resources);
    fs::create_directory(root / L"private");
    auto image = resources / L"worker.exe";
    fs::copy_file(executable(), image);
    {
        std::ofstream(resources / L"allowed.txt") << "ALLOWED";
    }

    {
        std::ofstream(root / L"private/secret.txt") << "PRIVATE_TEST_ONLY";
    }

    seal(resources, user, package, L"GRGX");
    seal(image, user, package, L"GRGX");
    seal(resources / L"allowed.txt", user, package, L"GR");
    seal(root / L"private", user, package, L"");
    seal(root / L"private/secret.txt", user, package, L"");
    SECURITY_ATTRIBUTES inherited { sizeof(inherited), nullptr, TRUE };
    HANDLE read_raw = nullptr, write_raw = nullptr;
    require(CreatePipe(&read_raw, &write_raw, &inherited, 4096), "private report pipe");
    Handle read(read_raw), write(write_raw);
    require(SetHandleInformation(read.get(), HANDLE_FLAG_INHERIT, 0), "private pipe reader");
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited,
        OPEN_EXISTING, 0, nullptr));
    Handle private_handle(CreateFileW((root / L"private/secret.txt").c_str(), GENERIC_READ,
        FILE_SHARE_READ, &inherited, OPEN_EXISTING, 0, nullptr));
    require(input && private_handle, "fixture handles");
    auto mode = std::wstring_view(argv[3]);
    auto hold = mode == L"hold";
    auto internet_client = mode == L"internet-client";
    Launch launch;
    launch.executable = image.wstring();
    launch.directory = resources.wstring();
    if (hold || internet_client)
        launch.arguments = { L"--worker", std::wstring(mode) };
    else
        launch.arguments
            = { L"--worker", resources.wstring(), (root / L"private/secret.txt").wstring(),
                  std::to_wstring(reinterpret_cast<uintptr_t>(private_handle.get())), argv[2] };
    if (internet_client)
        launch.network = NetworkAccess::InternetClient;
    launch.inherited = { input.get(), write.get() };
    launch.input = input.get();
    launch.output = launch.error = write.get();

    // Reject malformed caller contracts before creating an executable child.
    auto rejected = [&](Launch const& invalid) {
        Failure failure;
        require(
            !Child::create(profile, invalid, failure) && failure.code == ERROR_INVALID_PARAMETER,
            "invalid launch contract rejected");
    };

    auto invalid = launch;
    invalid.executable = L"relative.exe";
    rejected(invalid);
    invalid = launch;
    invalid.arguments.emplace_back(L"bad\0argument", 12);
    rejected(invalid);
    invalid = launch;
    invalid.inherited.push_back(write.get());
    rejected(invalid);
    invalid = launch;
    invalid.error = private_handle.get();
    rejected(invalid);
    invalid = launch;
    invalid.inherited.push_back(read.get()); // Deliberately non-inheritable.
    rejected(invalid);

    auto child = Child::create(profile, launch, error);
    if (!child) {
        std::cerr << error.operation << ": " << error.code << '\n';
        return 1;
    }

    if (internet_client) {
        require(
            verify_token(child->process(), profile->sid(), error, NetworkAccess::InternetClient),
            "suspended token carries the exact Internet client capability");
        require(!verify_token(child->process(), profile->sid(), error),
            "suspended token fails the renderer capability policy");
        require(child->resume(error), "resume capability test child");
        DWORD status = 1;
        require(child->wait(10000, status, error) && status == 0, "worker verifies its own token");
        child.reset();
        require(profile->remove(error), "remove capability test profile");
        std::cout << "PASS exact AppContainer Internet client capability before and after resume\n";
        return 0;
    }

    std::unique_ptr<SandboxNetworkProbe::Observer> network_observer;
    if (std::wstring(argv[3]) == L"checks") {
        network_observer = std::make_unique<SandboxNetworkProbe::Observer>(image.c_str(),
            profile->sid(), static_cast<UINT16>(std::stoul(argv[2])), child->process(), audit);
    }

    Failure busy;
    require(
        !profile->remove(busy) && busy.code == ERROR_BUSY, "profile lifetime while child exists");
    write.reset(); // Only the child retains its report writer now.
    std::cout << "{\"pid\":" << child->pid() << ",\"profile\":" << json(profile->name())
              << ",\"suspended\":true}\n"
              << std::flush;
    std::string signal;
    require(static_cast<bool>(std::getline(std::cin, signal)) && signal == "GO",
        "independent token observation before resume");
    if (network_observer)
        network_observer->arm();
    require(child->resume(error), "resume isolated worker");
    if (hold) {
        auto running = read_file(read.get());
        require(running == "WORKER_RUNNING\n", "actual worker executed before broker loss");
        std::cout << "{\"running\":" << child->pid() << "}\n" << std::flush;
        Sleep(INFINITE);
    }

    DWORD status = 1;
    require(child->wait(10000, status, error), "bounded worker completion");
    std::string report;
    for (;;) {
        auto part = read_file(read.get());
        if (part.empty())
            break;
        report += part;
        require(report.size() < 4096, "bounded worker report");
    }

    if (network_observer) {
        FILETIME birth {}, exit {}, kernel {}, user {};
        require(GetProcessTimes(child->process(), &birth, &exit, &kernel, &user),
            "actual completed child times");
        network_observer->finish(exit);
        auto records = network_observer->records();
        require(!report.empty() && report.back() == '\n', "complete worker report");
        report.pop_back();
        std::cout << "{\"worker\":" << report << ",\"childExit\":" << status
                  << ",\"kernel\":{\"retainedIdentity\":true,\"pid\":" << child->pid()
                  << ",\"birth\":\"" << SandboxNetworkProbe::timestamp(birth) << "\",\"armed\":\""
                  << network_observer->armed_at() << "\",\"exit\":\""
                  << SandboxNetworkProbe::timestamp(exit) << "\",\"events\":[";
        bool first = true;
        for (auto const& record : records) {
            if (!first)
                std::cout << ',';
            first = false;
            std::cout << "{\"type\":\"capability-drop\",\"localPort\":" << record.local_port
                      << ",\"remotePort\":" << std::stoul(argv[2]) << ",\"filter\":\""
                      << record.filter << "\",\"capability\":" << record.capability << '}';
        }

        std::cout << "],\"diagnostics\":" << network_observer->diagnostics()
                  << ",\"observation\":" << network_observer->observation() << "}}\n"
                  << std::flush;
        network_observer.reset(); // Revoke observer before Child/Profile retirement.
    } else {
        std::cout << report << std::flush;
    }

    child.reset();
    require(profile->remove(error), "remove owned profile");
    require(!Child::create(profile, launch, error) && error.code == ERROR_INVALID_PARAMETER,
        "removed profile cannot launch");
    return static_cast<int>(status);
}

int wmain(int argc, wchar_t** argv)
{
    try {
        require(_setmode(_fileno(stdout), _O_BINARY) != -1, "binary report stream");
        std::cout << std::boolalpha;
        return run_probe(argc, argv);
    } catch (std::exception const& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
