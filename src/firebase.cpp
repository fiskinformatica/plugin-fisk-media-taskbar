#include "firebase.hpp"
#include <winhttp.h>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <memory>
#include <sstream>
#include <iomanip>
#include <ctime>

using namespace std::chrono;
using json=nlohmann::json;

// Firebase API key from web project .env
static constexpr wchar_t DEFAULT_FIREBASE_KEY[] = L"AIzaSyBRkXbf3MKMTAWN615MaLI5N5Gl222eUaE";
static constexpr wchar_t DEFAULT_PROJECT_ID[] = L"fisk-media-player-23125";

struct Close {
    void operator()(void* h) const { if(h) WinHttpCloseHandle(h); }
};
using Http = std::unique_ptr<void, Close>;

static std::wstring wide(const std::string& s) {
    if(s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if(len <= 0) return {};
    std::wstring result(len - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &result[0], len);
    return result;
}

static std::string narrow(const std::wstring& s) {
    if(s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if(len <= 0) return {};
    std::string result(len - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, &result[0], len, nullptr, nullptr);
    return result;
}

static std::filesystem::path get_app_data_path() {
    PWSTR p = nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) {
        throw std::runtime_error("Failed to get LocalAppData path");
    }
    std::filesystem::path path = p;
    CoTaskMemFree(p);
    path /= "FiskMediaWidget";
    std::filesystem::create_directories(path);
    return path;
}

void log_diagnostic(const std::wstring& message) {
    try {
        auto path = get_app_data_path() / "logs";
        std::filesystem::create_directories(path);
        
        path /= "diagnostic.log";
        std::ofstream log(path, std::ios::app);
        if(!log) return;
        
        // Limit log file size
        auto size = std::filesystem::file_size(path);
        if(size > 1024 * 1024) { // 1MB
            log.close();
            std::filesystem::remove(path.wstring() + L".1");
            std::filesystem::rename(path, path.wstring() + L".1");
            log.open(path, std::ios::app);
        }
        
        auto now = system_clock::now();
        auto time_t = system_clock::to_time_t(now);
        std::tm tm;
        localtime_s(&tm, &time_t);
        
        log << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << " " 
            << narrow(message) << "\n";
    } catch(...) {
        // Ignore logging errors
    }
}

Config load_config() {
    try {
        auto path = get_app_data_path() / "config.json";
        
        // Create default config if doesn't exist
        if(!std::filesystem::exists(path)) {
            std::ofstream out(path);
            json j;
            j["projectId"] = narrow(std::wstring(DEFAULT_PROJECT_ID));
            j["apiKey"] = narrow(std::wstring(DEFAULT_FIREBASE_KEY));
            j["directPinField"] = "";
            j["experimentalOverlay"] = true;
            out << j.dump(2);
            out.close();
            
            log_diagnostic(L"Created default config with Firebase credentials");
        }
        
        std::ifstream in(path);
        if(!in) {
            log_diagnostic(L"ERROR: Cannot read config file");
            throw std::runtime_error("Cannot read config");
        }
        
        json j = json::parse(in);
        
        Config cfg;
        cfg.project = wide(j.value("projectId", narrow(std::wstring(DEFAULT_PROJECT_ID))));
        cfg.key = wide(j.value("apiKey", narrow(std::wstring(DEFAULT_FIREBASE_KEY))));
        cfg.directField = j.value("directPinField", std::string{});
        cfg.overlay = j.value("experimentalOverlay", true);
        
        // Use defaults if config has empty values
        if(cfg.project.empty()) cfg.project = DEFAULT_PROJECT_ID;
        if(cfg.key.empty()) cfg.key = DEFAULT_FIREBASE_KEY;
        
        log_diagnostic(L"Config loaded - Project: " + cfg.project + L", Overlay: " + (cfg.overlay ? L"true" : L"false"));
        
        return cfg;
    } catch(const std::exception& e) {
        log_diagnostic(L"ERROR loading config: " + wide(e.what()));
        
        // Return defaults
        Config cfg;
        cfg.project = DEFAULT_PROJECT_ID;
        cfg.key = DEFAULT_FIREBASE_KEY;
        cfg.overlay = true;
        return cfg;
    }
}

static bool safe(const std::wstring& s) {
    return !s.empty() && s.find_first_not_of(
        L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"
    ) == std::wstring::npos;
}

// Record only transport metadata; request paths may contain credentials.
static bool send_logged(HINTERNET req, const wchar_t* service) {
    auto start=steady_clock::now();
    BOOL sent=WinHttpSendRequest(req,WINHTTP_NO_ADDITIONAL_HEADERS,0,nullptr,0,0,0);
    DWORD error=sent?0:GetLastError();
    BOOL received=sent && WinHttpReceiveResponse(req,nullptr);
    if(sent && !received) error=GetLastError();
    DWORD status=0, size=sizeof(status);
    if(received && !WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                         nullptr,&status,&size,nullptr)) error=GetLastError();
    log_diagnostic(std::wstring(service)+L" HTTP="+std::to_wstring(status)+
        L" WinHTTP="+std::to_wstring(error)+L" duration_ms="+
        std::to_wstring(duration_cast<milliseconds>(steady_clock::now()-start).count()));
    return received && !error;
}

// Sync time from external API
TimeSync sync_external_time() {
    log_diagnostic(L"Starting external time sync...");
    
    static Http session{WinHttpOpen(
        L"FiskMediaWidget/2.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    )};
    
    if(!session) {
        log_diagnostic(L"ERROR: Failed to create WinHTTP session");
        throw std::runtime_error("Failed to create session");
    }
    
    WinHttpSetTimeouts(session.get(), 6000, 6000, 6000, 6000);
    
    // Try timeapi.io first
    try {
        Http conn{WinHttpConnect(session.get(), L"timeapi.io", 443, 0)};
        if(!conn) throw std::runtime_error("connect");
        
        Http req{WinHttpOpenRequest(
            conn.get(),
            L"GET",
            L"/api/time/current/zone?timeZone=America/Sao_Paulo",
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE
        )};
        
        if(!req) throw std::runtime_error("request");
        
        if(!send_logged(req.get(), L"TimeAPI")) {
            throw std::runtime_error("network");
        }
        
        DWORD status = 0, size = sizeof(status);
        if(!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &status, &size, nullptr)) {
            throw std::runtime_error("status");
        }
        
        if(status != 200) {
            log_diagnostic(L"timeapi.io returned HTTP " + std::to_wstring(status));
            throw std::runtime_error("http_status");
        }
        
        std::string body;
        char buf[4096];
        DWORD n;
        do {
            if(!WinHttpReadData(req.get(), buf, sizeof(buf), &n)) break;
            body.append(buf, n);
        } while(n > 0);
        
        json j = json::parse(body);
        
        int year = j.value("year", 0);
        int month = j.value("month", 0);
        int day = j.value("day", 0);
        int hour = j.value("hour", 0);
        int minute = j.value("minute", 0);
        int second = j.value("seconds", 0);
        
        if(year < 2024 || month < 1 || month > 12 || day < 1 || day > 31) {
            log_diagnostic(L"ERROR: Invalid timeapi.io response");
            throw std::runtime_error("invalid_time");
        }
        
        // Calculate wall clock time in São Paulo (as UTC epoch)
        auto sp_wall = sys_days{year_month_day{std::chrono::year{year}, std::chrono::month{(unsigned)month}, std::chrono::day{(unsigned)day}}}
                     + hours{hour} + minutes{minute} + seconds{second};
        
        auto anchor = steady_clock::now();
        
        log_diagnostic(L"Time synced via timeapi.io: " + 
                      std::to_wstring(year) + L"-" + 
                      std::to_wstring(month) + L"-" + 
                      std::to_wstring(day) + L" " +
                      std::to_wstring(hour) + L":" +
                      std::to_wstring(minute) + L":" +
                      std::to_wstring(second));
        
        return {sp_wall, anchor};
    } catch(const std::exception& e) {
        log_diagnostic(L"timeapi.io failed: " + wide(e.what()) + L", trying worldtimeapi.org...");
    }
    
    // Fallback to worldtimeapi.org
    try {
        Http conn{WinHttpConnect(session.get(), L"worldtimeapi.org", 443, 0)};
        if(!conn) throw std::runtime_error("connect");
        
        Http req{WinHttpOpenRequest(
            conn.get(),
            L"GET",
            L"/api/timezone/America/Sao_Paulo",
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE
        )};
        
        if(!req) throw std::runtime_error("request");
        
        if(!send_logged(req.get(), L"WorldTimeAPI")) {
            throw std::runtime_error("network");
        }
        
        DWORD status = 0, size = sizeof(status);
        if(!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &status, &size, nullptr)) {
            throw std::runtime_error("status");
        }
        
        if(status != 200) {
            log_diagnostic(L"worldtimeapi.org returned HTTP " + std::to_wstring(status));
            throw std::runtime_error("http_status");
        }
        
        std::string body;
        char buf[4096];
        DWORD n;
        do {
            if(!WinHttpReadData(req.get(), buf, sizeof(buf), &n)) break;
            body.append(buf, n);
        } while(n > 0);
        
        json j = json::parse(body);
        std::string datetime = j.value("datetime", "");
        
        if(datetime.empty()) {
            log_diagnostic(L"ERROR: Invalid worldtimeapi.org response");
            throw std::runtime_error("invalid_time");
        }
        
        // Parse ISO 8601: 2024-12-03T01:05:03.810-03:00
        std::istringstream iss(datetime);
        int year, month, day, hour, minute, second;
        char sep;
        iss >> year >> sep >> month >> sep >> day >> sep >> hour >> sep >> minute >> sep >> second;
        
        auto sp_wall = sys_days{year_month_day{std::chrono::year{year}, std::chrono::month{(unsigned)month}, std::chrono::day{(unsigned)day}}}
                     + hours{hour} + minutes{minute} + seconds{second};
        
        auto anchor = steady_clock::now();
        
        log_diagnostic(L"Time synced via worldtimeapi.org: " + wide(datetime));
        
        return {sp_wall, anchor};
    } catch(const std::exception& e) {
        log_diagnostic(L"worldtimeapi.org failed: " + wide(e.what()) + L", trying authenticated HTTPS Date...");
    }

    // The TLS-authenticated Firestore origin provides a UTC Date header. Reject
    // redirects and malformed dates instead of trusting an arbitrary origin.
    Http conn{WinHttpConnect(session.get(), L"firestore.googleapis.com", 443, 0)};
    if(!conn) throw std::runtime_error("time fallback connect");
    Http req{WinHttpOpenRequest(conn.get(), L"HEAD", L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if(!req) throw std::runtime_error("time fallback request");
    DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect) ||
       !send_logged(req.get(), L"Firestore Date"))
        throw std::runtime_error("time fallback network");
    DWORD status=0, statusSize=sizeof status;
    if(!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            nullptr, &status, &statusSize, nullptr) || status < 200 || status >= 500 ||
       (status >= 300 && status < 400))
        throw std::runtime_error("time fallback HTTP status");
    SYSTEMTIME utc{}; DWORD dateSize=sizeof utc;
    if(!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_DATE | WINHTTP_QUERY_FLAG_SYSTEMTIME,
                            nullptr, &utc, &dateSize, nullptr))
        throw std::runtime_error("time fallback invalid Date");
    year_month_day date{year{utc.wYear},month{utc.wMonth},day{utc.wDay}};
    if(!date.ok() || utc.wYear < 2024 || utc.wHour > 23 || utc.wMinute > 59 || utc.wSecond > 59)
        throw std::runtime_error("time fallback invalid Date");
    auto instant=sys_days{date}+hours{utc.wHour}+minutes{utc.wMinute}+seconds{utc.wSecond};
    log_diagnostic(L"Time synchronized using Firestore HTTPS Date");
    return {instant-hours{3}, steady_clock::now()};
}

Result fetch_pin(const Config& c, const std::shared_future<TimeSync>& timeFuture) {
    try {
        if(!safe(c.project) || !safe(c.key)) {
            log_diagnostic(L"ERROR: Invalid Firebase configuration");
            return {"", L"Configure o Firebase"};
        }
        
        log_diagnostic(L"Fetching PIN from Firebase...");
        
        static Http session{WinHttpOpen(
            L"FiskMediaWidget/2.0",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        )};
        
        if(!session) {
            log_diagnostic(L"ERROR: Failed to create WinHTTP session");
            throw std::runtime_error("session");
        }
        
        WinHttpSetTimeouts(session.get(), 10000, 10000, 10000, 10000);
        
        Http conn{WinHttpConnect(session.get(), L"firestore.googleapis.com", 443, 0)};
        if(!conn) {
            log_diagnostic(L"ERROR: Failed to connect to Firestore");
            throw std::runtime_error("connect");
        }
        
        auto path = L"/v1/projects/" + c.project + 
                   L"/databases/(default)/documents/config/access?key=" + c.key;
        
        log_diagnostic(L"Request URL: /v1/projects/" + c.project + L"/databases/(default)/documents/config/access");
        
        Http req{WinHttpOpenRequest(
            conn.get(),
            L"GET",
            path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE
        )};
        
        if(!req) {
            log_diagnostic(L"ERROR: Failed to create request");
            throw std::runtime_error("request");
        }
        
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
        
        if(!send_logged(req.get(), L"Firestore")) {
            log_diagnostic(L"ERROR: Network request failed");
            throw std::runtime_error("network");
        }
        
        DWORD status = 0, size = sizeof(status);
        if(!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &status, &size, nullptr)) {
            log_diagnostic(L"ERROR: Failed to read HTTP status");
            throw std::runtime_error("status");
        }
        
        log_diagnostic(L"Firebase HTTP status: " + std::to_wstring(status));
        
        if(status != 200) {
            if(status == 401 || status == 403) {
                log_diagnostic(L"ERROR: Firebase access denied - check API key and Firestore rules");
                return {"", L"Acesso não autorizado"};
            }
            log_diagnostic(L"ERROR: Firebase returned HTTP " + std::to_wstring(status));
            return {"", L"Firebase indisponível"};
        }
        
        std::string body;
        char buf[4096];
        DWORD n;
        do {
            if(!WinHttpReadData(req.get(), buf, sizeof(buf), &n)) {
                log_diagnostic(L"ERROR: Failed to read response body");
                throw std::runtime_error("read");
            }
            body.append(buf, n);
            if(body.size() > 262144) {
                log_diagnostic(L"ERROR: Response too large");
                throw std::runtime_error("size");
            }
        } while(n > 0);
        
        log_diagnostic(L"Received " + std::to_wstring(body.size()) + L" bytes from Firebase");
        
        json doc = json::parse(body);
        
        if(!doc.contains("fields")) {
            log_diagnostic(L"ERROR: Missing 'fields' in Firebase document");
            throw std::runtime_error("missing_fields");
        }
        
        // Calculate current day in São Paulo
        const auto time = timeFuture.get();
        auto elapsed = duration_cast<seconds>(steady_clock::now() - time.anchor);
        auto current_sp = time.time + elapsed;
        auto day = floor<days>(current_sp);
        
        auto day_count = day.time_since_epoch().count();
        log_diagnostic(L"Time anchor: " + std::to_wstring(time.time.time_since_epoch().count()) + 
                      L"s, Elapsed: " + std::to_wstring(elapsed.count()) +
                      L"s, Current SP: " + std::to_wstring(current_sp.time_since_epoch().count()) +
                      L"s, Day number: " + std::to_wstring(day_count));
        
        auto pin = resolve_pin(doc.at("fields"), day, c.directField);
        
        log_diagnostic(L"PIN calculated successfully");
        
        return {
            pin.value,
            L"PIN sincronizado",
            sys_seconds{pin.next} + hours{3}
        };
        
    } catch(const json::exception& e) {
        log_diagnostic(L"ERROR parsing JSON: " + wide(e.what()));
        return {"", L"Erro de formato"};
    } catch(const std::exception& e) {
        log_diagnostic(L"ERROR in fetch_pin: " + wide(e.what()));
        return {"", L"Falha de sincronização"};
    }
}
