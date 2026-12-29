#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ast.hpp"
#include "codegen_cpp.hpp"
#include "ryu_frontend.hpp"
#include "type_checker.hpp"
#include "pkg_manager.hpp"
#include "embedded_assets.hpp"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <limits.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#ifndef RYU_VERSION
#define RYU_VERSION "0.2.9"
#endif

static std::string get_self_executable_path() {
#if defined(_WIN32)
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return (len > 0) ? std::string(buf, len) : std::string("");
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) {
        return std::string(buf);
    }
    return "";
#else
    char buf[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len != -1) {
        buf[len] = '\0';
        return std::string(buf);
    }
    return "";
#endif
}

// シェル引数のクォート処理（cmd.exe / sh 両対応）
static std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        out += (c == '\'') ? "'\\''" : std::string(1, c);
    }
    out.push_back('\'');
    return out;
#endif
}

static std::string read_file(const fs::path& path) {
    std::ifstream ifs(path);
    if (!ifs) {
        throw std::runtime_error("ファイルを開けません: " + path.string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

static void print_basic_modules() {
    std::cout << "Standard Modules:\n"
              << "  datetime\n"
              << "  json\n"
              << "  os\n"
              << "  pathlib\n"
              << "  random\n"
              << "  re\n"
              << "  sys\n"
              << "  time\n"
              << "  typing\n"
              << "  zoneinfo\n"
              << "\nUsage: ryuc -b <module_name> to see functions.\n";
}

static bool print_module_functions(const std::string& mod) {
    if (mod == "datetime") {
        std::cout << "datetime:\n"
                  << "  - now() -> str\n"
                  << "  - date() -> str\n"
                  << "  - time() -> str\n"
                  << "  - UTC\n"
                  << "  - timedelta()\n"
                  << "  - timezone()\n";
        return true;
    }
    if (mod == "json") {
        std::cout << "json:\n"
                  << "  - load(f) -> int/str\n"
                  << "  - dump(data, f, ensure_ascii=false, indent=4) -> void\n";
        return true;
    }
    if (mod == "os") {
        std::cout << "os:\n"
                  << "  - getcwd() -> str\n"
                  << "  - getenv(key: str) -> str\n"
                  << "  - chdir(path: str) -> void\n"
                  << "  - name() -> str\n"
                  << "  - path\n"
                  << "      - exists(path: str) -> int\n"
                  << "      - expanduser(path: str) -> str\n"
                  << "      - abspath(path: str) -> str\n"
                  << "  - system(cmd: str) -> int\n";
        return true;
    }
    if (mod == "pathlib") {
        std::cout << "pathlib:\n"
                  << "  - Path\n";
        return true;
    }
    if (mod == "random") {
        std::cout << "random:\n"
                  << "  - randict(num1: int, num2: int) -> int\n";
        return true;
    }
    if (mod == "re") {
        std::cout << "re\n"
                  << "  - search(pattern, s) -> Match || None\n"
                  << "  - match(pattern, s) -> Match || None\n"
                  << "  - findall(pattern, s) -> list\n"
                  << "  - sub(pattern, repl, s) -> str\n"
                  << "  - split(pattern, s) -> list\n";
        return true;
    }
    if (mod == "sys") {
        std::cout << "sys:\n"
                  << "  - executable() -> str\n"
                  << "  - version() -> str\n"
                  << "  - platform() -> str\n"
                  << "  - exit(code: str or int) -> void\n"
                  << "  - argv() -> list\n";
        return true;
    }
    if (mod == "time") {
        std::cout << "time:\n"
                  << "  - sleep(seconds: int) ->  void\n";
        return true;
    }
    if (mod == "typing") {
        std::cout << "typing\n"
                  << "  - Any -> Any\n";
        return true;
    }
    if (mod == "zoneinfo") {
        std::cout << "zoneinfo\n"
                  << "  - ZoneInfo() -> \n";
        return true;
    }
    std::cerr << "エラー: モジュール '" << mod << "' は見つかりません。\n";
    return false;
}

static bool print_full_module_functions(const std::string& mod) {
    if (mod == "datetime") {
        std::cout << "datetime (full):\n"
                  << "  - now() -> str\n"
                  << "  - UTC() -> str\n"
                  << "  - strftime('%Y/%m/%d') -> str\n"
                  << "  - timedelta() -> str\n"
                  << "  - timezone(td, 'JST') -> str\n";
        return true;
    }
    if (mod == "json") {
        std::cout << "json (full):\n"
                  << "  - load(f) -> str/str\n"
                  << "  - dump(data, f, ensure_ascii=falsem indent=4) -> void\n";
        return true;
    }
    if (mod == "os") {
        std::cout << "os (full):\n"
                  << "  - getcwd() -> str\n"
                  << "  - getenv(key: str) -> str\n"
                  << "  - chdir(path: str) -> void\n"
                  << "  - name() -> str\n"
                  << "  - path\n"
                  << "      - exists(path: str) -> int\n"
                  << "      - expanduser(path: str) -> str\n"
                  << "      - abspath(path: str) -> str\n"
                  << "  - system(cmd: str) -> int\n";
       return true;
    }
    if (mod == "pathlib") {
        std::cout << "pathlib (full):\n"
                  << "  - Path()\n";
        return true;
    }
    if (mod == "random") {
        std::cout << "random (full):\n"
                  << "  - randict(num1: int, num2: int) -> int\n";
        return true;
    }
    if (mod == "re") {
        std::cout << "re (full):\n"
                  << "  - search(pattern, s) -> Match || None\n"
                  << "  - match(pattern, s) -> Match || None\n"
                  << "  - findall(pattern, s) -> list\n"
                  << "  - sub(pattern, repl, s) -> str\n"
                  << "  - split(pattern, s) -> list\n";
        return true;
    }
    if (mod == "sys") {
        std::cout << "sys (full):\n"
                  << "  - argv() -> list\n"
                  << "  - executable() -> str\n"
                  << "  - platform() -> str\n"
                  << "  - version() -> str\n"
                  << "  - exit(code: str or int) -> void\n";
        return true;
    }
    if (mod == "time") {
        std::cout << "time (full):\n"
                  << "  - sleep(seconds: int) -> void\n";
        return true;
    }
    if (mod == "typing") {
        std::cout << "typing (full):\n"
                  << "  - Any -> Any\n";
        return true;
    }
    if (mod == "zoneinfo") {
        std::cout << "zoneinfo (full):\n"
                  << "  - ZoneInfo \n";
        return true;
    }
    std::cerr << "エラー: モジュール '" << mod << "' は見つかりません。\n";
    return false;
}
static void print_full_basic_modules() {
    std::cout << "Full Basic Modules:\n"
              << "  datetime\n"
              << "  json\n"
              << "  os\n"
              << "  pathlib\n"
              << "  random\n"
              << "  re\n"
              << "  sys\n"
              << "  time\n"
              << "  typing\n"
              << "  zoneinfo\n"
              << "\nUsage: ryuc -b -f <module_name> to see full functions.\n";
}

static void print_planned_to_be_modules() {
    std::cout << "Planned to be modules:\n"
              << "  http:\n"
              << "    - cookies\n"
              << "        - SimpleCookie() -> dict\n"
              << "    - cookiejar\n";
}

namespace {

std::string get_mime_type(const fs::path& p) {
    std::string ext = p.extension().string();
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".css")  return "text/css; charset=utf-8";
    if (ext == ".js")   return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".txt")  return "text/plain; charset=utf-8";
    if (ext == ".png")  return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif")  return "image/gif";
    if (ext == ".svg")  return "image/svg+xml";
    return "application/octet-stream";
}

class StaticFileHandler final : public ryu_rt::BaseHTTPRequestHandler {
public:
    explicit StaticFileHandler(fs::path root_dir) : root_dir_(std::move(root_dir)) {}

    void do_GET() override {
        // クエリ文字列を除去
        std::string req_path = path;
        if (auto q = req_path.find('?'); q != std::string::npos) {
            req_path = req_path.substr(0, q);
        }
        if (req_path.empty() || req_path[0] != '/') {
            req_path = "/" + req_path;
        }

        // パストラバーサル防止（正規化後に root_dir_ 配下か確認）
        fs::path rel = req_path.substr(1);
        fs::path target = fs::weakly_canonical(root_dir_ / rel);
        fs::path root_canon = fs::weakly_canonical(root_dir_);

        if (target.string().rfind(root_canon.string(), 0) != 0) {
            send_response(403);
            send_header("Content-Type", "text/plain; charset=utf-8");
            end_headers();
            wfile_write("403 Forbidden\n");
            return;
        }

        if (fs::is_directory(target)) {
            fs::path index_file = target / "index.html";
            if (fs::is_regular_file(index_file)) {
                target = index_file;
            } else {
                // ディレクトリ一覧を簡易HTMLで返す
                std::ostringstream html;
                html << "<!doctype html><html><head><meta charset=\"utf-8\">"
                     << "<title>Index of " << req_path << "</title></head><body>"
                     << "<h1>Index of " << req_path << "</h1><ul>";
                for (const auto& entry : fs::directory_iterator(target)) {
                    std::string name = entry.path().filename().string();
                    if (entry.is_directory()) name += "/";
                    html << "<li><a href=\"" << name << "\">" << name << "</a></li>";
                }
                html << "</ul></body></html>";
                std::string body = html.str();
                send_response(200);
                send_header("Content-Type", "text/html; charset=utf-8");
                send_header("Content-Length", std::to_string(body.size()));
                end_headers();
                wfile_write(body);
                return;
            }
        }

        if (!fs::is_regular_file(target)) {
            send_response(404);
            send_header("Content-Type", "text/plain; charset=utf-8");
            end_headers();
            wfile_write("404 Not Found\n");
            return;
        }

        std::ifstream ifs(target, std::ios::binary);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string body = oss.str();

        send_response(200);
        send_header("Content-Type", get_mime_type(target));
        send_header("Content-Length", std::to_string(body.size()));
        end_headers();
        wfile_write(body);
    }

private:
    fs::path root_dir_;
};

static int run_http_server_cli(int argc, char** argv) {
    int port = 8000;
    std::string bind_addr = "0.0.0.0";
    fs::path serve_dir = fs::current_path();

    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "-d" || a == "--directory") && i + 1 < argc) {
            serve_dir = argv[++i];
        } else if ((a == "-b" || a == "--bind") && i + 1 < argc) {
            bind_addr = argv[++i];
        } else {
            try {
                port = std::stoi(a);
            } catch (...) {
                std::cerr << "エラー: 無効なオプションまたはポート番号です: " << a << "\n";
                return 1;
            }
        }
    }

    if (!fs::is_directory(serve_dir)) {
        std::cerr << "エラー: ディレクトリが見つかりません: " << serve_dir.string() << "\n";
        return 1;
    }

    std::cout << "Serving HTTP on " << bind_addr << " port " << port
              << " (" << fs::weakly_canonical(serve_dir).string() << ") ...\n";

    try {
        ryu_rt::ThreadingHTTPServer server(
            bind_addr,
            port,
            [serve_dir]() {
                return std::make_unique<StaticFileHandler>(serve_dir);
            }
        );
        server.serve_forever();
    } catch (const std::exception& e) {
        std::cerr << "エラー: " << e.what() << "\n";
        return 1;
    }
    return 0;
}

static int run_venv_cli(int argc, char** argv) {
    const char* home = std::getenv("HOME");
    if (home) {
        fs::path flag_file = fs::path(home) / ".local" / "opt" / "ryu-lang" / "venv_enabled";
        if (!fs::exists(flag_file)) {
            std::cerr << "エラー: venv 機能はインストールされていません。\n"
                      << "インストーラーを再実行して 「Ryu (仮想環境 (venv))」を選択してください。\n";
            return 1;
        }
    }
    
    if (argc < 1) {
        std::cerr << "エラー: venv のファルダ名を指定してください。\n"
                  << "Usage: ryuc -m venv <folder_name>\n";
        return 1;
    }

    std::string folder_name = argv[0];
    fs::path venv_dir = fs::current_path() / folder_name;
    fs::path modules_dir = venv_dir / "lib" / "modules";

    try {
        // <folder_name>/lib/modules を再帰的に作成
        fs::create_directories(modules_dir);

        // venv の管理・設定ファイルを生成
        std::ofstream cfg(venv_dir / "ryuvenv.cfg");
        if (cfg) {
            cfg << "version = " << RYU_VERSION << "\n"
                << "modules_dir = lib/modules\n";
        }

        std::cout << "仮想環境 (venv) を作成しました: " << venv_dir.string() << "\n"
                  << "外部モジュール配置先: " << modules_dir.string() << "\n";
         return 0;
    } catch (const std::exception& e) {
        std::cerr << "エラー: venv の作成に失敗しました: " << e.what() << "\n";
        return 1;
    }
}

// カレントディレクトリ配下から venv の lib/modules ディレクトリを探す
static fs::path find_venv_modules_dir(const fs::path& base_dir = fs::current_path()) {
    for (const auto& entry : fs::directory_iterator(base_dir)) {
        if (entry.is_directory()) {
            fs::path candidate = entry.path() / "lib" / "modules";
            if (fs::exists(candidate) && fs::is_directory(candidate)) {
                return candidate;
            }
        }
    }
    return {};
}

// ryuc pkg install <module_name> / ryuc pkg list
static int run_pkg_install_cli(int argc, char** argv) {
    if (argc < 1) {
        std::cerr << "Usage:\n"
                  << "  ryuc pkg install <module_name>\n"
                  << "  ryuc pkg list\n";
        return 1;
    }

    fs::path modules_dir = find_venv_modules_dir();
    if (modules_dir.empty()) {
        std::cerr << "エラー: カレントディレクトリに venv が見つかりません。\n"
                  << "先に 'ryuc -m venv <venv_name>' を実行してください。\n";
        return 1;
    }

    std::string subcmd = argv[0];

    // ryuc pkg list
    if (subcmd == "list") {
        std::cout << "インストール済みモジュール (" << modules_dir.string() << "):\n";
        bool found = false;
        for (const auto& entry : fs::directory_iterator(modules_dir)) {
            if (entry.is_directory()) {
                std::cout << "  - " << entry.path().filename().string() << "\n";
                found = true;
            }
        }
        if (!found) {
            std::cout << "  (なし)\n";
        }
        return 0;
    }

    // ryuc pkg install <module_name>
    if (subcmd == "install") {
        if (argc < 2) {
            std::cerr << "エラー: インストールするモジュール名を指定してください。\n"
                      << "Usage: ryuc pkg install <module_name>\n";
            return 1;
        }

        std::string mod_name = argv[1];
        fs::path temp_repo = fs::temp_directory_path() / "ryu_modules_repo";

        // 一時フォルダをクリーンアップして clone
        if (fs::exists(temp_repo)) {
            fs::remove_all(temp_repo);
        }

        std::string clone_cmd =
            "git clone --depth 1 https://github.com/ryuc-lang/modules.git " +
            shell_quote(temp_repo.string());

        std::cout << "リポジトリから '" << mod_name << "' を取得しています...\n";
        int ret = std::system(clone_cmd.c_str());
        if (ret != 0) {
            std::cerr << "エラー: github.com/ryuc-lang/modules.git の取得に失敗しました。\n";
            return 1;
        }

        fs::path src_mod = temp_repo / mod_name;
        if (!fs::exists(src_mod) || !fs::is_directory(src_mod)) {
            std::cerr << "エラー: モジュール '" << mod_name
                      << "' はリポジトリ内に見つかりませんでした。\n";
            fs::remove_all(temp_repo);
            return 1;
        }

        fs::path dst_mod = modules_dir / mod_name;
        if (fs::exists(dst_mod)) {
            fs::remove_all(dst_mod);
        }

        try {
            fs::copy(src_mod, dst_mod, fs::copy_options::recursive);
            fs::remove_all(temp_repo);
        } catch (const std::exception& e) {
            std::cerr << "エラー: モジュールの配置に失敗しました: " << e.what() << "\n";
            return 1;
        }

        std::cout << "インストール完了: " << mod_name << " -> " << dst_mod.string() << "\n";
        return 0;
    }

    std::cerr << "エラー: 不明なサブコマンド '" << subcmd << "'\n";
    return 1;
}

} // namespace

static void print_usage() {
    std::cout << "Usage:\n"
              << "  ryuc <file.ryu>\n"
              << "  ryuc -o <out> <file.ryu>\n"
              << "  ryuc --emit-cpp <file.ryu>\n"
              << "  ryuc --dump-ast <file.ryu>\n"
              << "  ryuc -b, --basic                         -> Standard modules list\n"
              << "  ryuc -b, --basic <module_name>           -> Functions in <module_name>\n"
              << "  ryuc -b -f, --basic --full               -> Fully usable modules list\n"
              << "  ryuc -b -f, --basic --full <module_name> -> Fully usable functions in <module_name>\n"
              << "  ryuc -b -p, --basic --plan               -> Planned Standard modules list\n"
              << "  ryuc -v, --version\n"
              << "  ryuc -h, --help\n"
              << "  ryuc pkg install <source>\n"
              << "  ryuc pkg list\n"
              << "  ryuc -m http.server [port] [-b|--bind <addr>] [-d|--directory <dir>]\n"
              << "  ryuc -m venv <folder_name>\n";
}

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    std::string arg1 = argv[1];
    if (arg1 == "--version" || arg1 == "-v") {
        std::cout << "ryuc " << RYU_VERSION << "\n";
        return 0;
    }
    if (arg1 == "--help" || arg1 == "-h") {
        print_usage();
        return 0;
    }
    if (arg1 == "--basic" || arg1 == "-b") {
        if (argc == 2) {
            print_basic_modules();
            return 0;
        }
        std::string arg2  = argv[2];
        if (arg2 == "--full" || arg2 == "-f") {
            if (argc >= 4) {
                return print_full_module_functions(argv[3]) ? 0 : 1;
            }
            print_full_basic_modules();
            return 0;
        }
        if (arg2 == "--plan" || arg2 == "-p") {
            print_planned_to_be_modules();
            return 0;
        }
        return print_module_functions(arg2) ? 0 : 1;
    }
    if (arg1 == "pkg") {
        return run_pkg_install_cli(argc - 2, argv + 2);
    }
    if (arg1 == "-m") {
        if (argc < 3) {
            std::cerr << "エラー: -m の後にモジュール名を指定してください。\n";
            return 1;
        }
        std::string mod = argv[2];
        if (mod == "http.server") {
            return run_http_server_cli(argc - 3, argv + 3);
        }
        if (mod == "venv") {
            return run_venv_cli(argc -3, argv + 3);
        }
        std::cerr << "エラー: モジュール '" << mod << "' は -m 実行に対応していません。\n";
        return 1;
    }

    bool emit_cpp = false;
    bool dump_ast = false;
    std::string output_path;
    std::string input_path;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--emit-cpp") {
            emit_cpp = true;
        } else if (a == "--dump-ast") {
            dump_ast = true;
        } else if (a == "-o" && i + 1 < argc) {
            output_path = argv[++i];
        } else {
            input_path = a;
        }
    }

    if (input_path.empty()) {
        std::cerr << "エラー: 入力ファイルが指定されていません。\n";
        return 1;
    }

    try {
        std::string source = read_file(input_path);

        ryu::Lexer lexer(source);
        auto tokens = lexer.tokenize();

        ryu::Parser parser(std::move(tokens));
        ryu::Program prog = parser.parse_program("__main__");

        if (dump_ast) {
            ryu::dump_program(prog, std::cout);
            return 0;
        }

        ryu::TypeChecker checker;
        checker.check(prog);

        ryu::CppCodeGen codegen;
        std::string cpp_code = codegen.generate(prog, &checker, nullptr);

        if (emit_cpp) {
            std::cout << cpp_code;
            return 0;
        }

        fs::path temp_dir = fs::temp_directory_path() / "ryu_build";
        fs::create_directories(temp_dir);
        fs::path temp_cpp = temp_dir / "ryu_temp.cpp";
        {
            std::ofstream ofs(temp_cpp);
            ofs << cpp_code;
        }

#ifdef _WIN32
        const fs::path default_bin = temp_dir / "ryu_out.exe";
#else
        const fs::path default_bin = temp_dir / "ryu_out";
#endif
        const fs::path out_bin = output_path.empty() ? default_bin : fs::path(output_path);

        // 単一バイナリ化済みのため外部ディレクトリへの -I は渡さない
        std::string script_name = fs::path(input_path).filename().string();
        std::string ryuc_path = get_self_executable_path();
        std::ostringstream cmd;
        cmd << "g++ -std=c++20 -O2 -Wno-free-nonheap-object "
            << "-DRYU_VERSION=\\\"" << RYU_VERSION << "\\\" "
            << "-DRYU_SCRIPT_NAME=\\\"" << script_name << "\\\" "
            << "-DRYU_EXECUTABLE_PATH=\\\"" << ryuc_path << "\\\" "
            << shell_quote(temp_cpp.string()) << " "
            << "-o " << shell_quote(out_bin.string());

        int ret = std::system(cmd.str().c_str());
        if (ret != 0) {
            std::cerr << "コンパイルに失敗しました。\n";
            return ret;
        }

        if (output_path.empty()) {
            return std::system(shell_quote(out_bin.string()).c_str());
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "エラー: " << e.what() << "\n";
        return 1;
    }
}
