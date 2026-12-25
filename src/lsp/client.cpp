// LSP client implementation — semantic intelligence for local-first tools.

#include <fkcpp/lsp/client.hpp>
#include <fkcpp/lsp/json.hpp>
#include <cstring>
#include <sstream>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>

namespace fkcpp::lsp {

// ---------------------------------------------------------------------------
// ServerProcess
// ---------------------------------------------------------------------------

ServerProcess::ServerProcess(const std::string& command,
                             const std::vector<std::string>& args)
    : command_(command), args_(args), pid_(-1), running_(false) {}

ServerProcess::~ServerProcess() { stop(); }

bool ServerProcess::start() {
  int stdin_pipe[2];
  int stdout_pipe[2];
  int stderr_pipe[2];

  if (pipe(stdin_pipe) < 0 || pipe(stdout_pipe) < 0 || pipe(stderr_pipe) < 0) {
    return false;
  }

  pid_ = fork();
  if (pid_ < 0) {
    close(stdin_pipe[0]);
    close(stdin_pipe[1]);
    close(stdout_pipe[0]);
    close(stdout_pipe[1]);
    close(stderr_pipe[0]);
    close(stderr_pipe[1]);
    return false;
  }

  if (pid_ == 0) {
    // Child: become the server process.
    close(stdin_pipe[1]);
    close(stdout_pipe[0]);
    close(stderr_pipe[1]);

    dup2(stdin_pipe[0], STDIN_FILENO);
    dup2(stdout_pipe[1], STDOUT_FILENO);
    dup2(stderr_pipe[0], STDERR_FILENO);  // Redirect stderr to our pipe

    close(stdin_pipe[0]);
    close(stdout_pipe[1]);
    close(stderr_pipe[0]);

    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(command_.c_str()));
    for (const auto& arg : args_) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    execvp(argv[0], argv.data());
    _exit(127);
  }

  // Parent: keep the other ends.
  close(stdin_pipe[0]);
  close(stdout_pipe[1]);
  close(stderr_pipe[0]);

  stdin_fd_ = stdin_pipe[1];
  stdout_fd_ = stdout_pipe[0];
  stderr_fd_ = stderr_pipe[1];  // We write to this, but don't read from it
  running_ = true;

  return true;
}

void ServerProcess::stop() {
  if (!running_) return;

  close(stdin_fd_);
  close(stdout_fd_);
  close(stderr_fd_);

  int status;
  if (waitpid(pid_, &status, WNOHANG) == 0) {
    usleep(100000);
    if (waitpid(pid_, &status, WNOHANG) == 0) {
      kill(pid_, SIGTERM);
      usleep(100000);
      if (waitpid(pid_, &status, WNOHANG) == 0) {
        kill(pid_, SIGKILL);
        waitpid(pid_, &status, 0);
      }
    }
  }

  running_ = false;
}

bool ServerProcess::write(const std::string& data) {
  if (!running_) return false;
  size_t written = 0;
  while (written < data.size()) {
    ssize_t n = ::write(stdin_fd_, data.data() + written, data.size() - written);
    if (n <= 0) return false;
    written += n;
  }
  return true;
}

std::string ServerProcess::read_line() {
  if (!running_) return "";
  std::string result;
  char c;
  while (true) {
    ssize_t n = ::read(stdout_fd_, &c, 1);
    if (n <= 0) break;
    if (c == '\n') break;
    result += c;
  }
  return result;
}

// ---------------------------------------------------------------------------
// Client
// ---------------------------------------------------------------------------

Client::Client() : next_request_id_(1) {}

Client::~Client() {
  for (auto& [lang, server] : servers_) {
    if (server) server->stop();
  }
}

bool Client::ensure_server(const std::string& language) {
  if (servers_.count(language)) {
    return servers_[language]->is_running();
  }

  auto command = get_server_command(language);
  if (command.first.empty()) {
    return false;
  }

  auto server = std::make_unique<ServerProcess>(command.first, command.second);
  if (!server->start()) {
    return false;
  }

  if (!initialize_server(*server)) {
    server->stop();
    return false;
  }

  servers_[language] = std::move(server);
  return true;
}

std::pair<std::string, std::vector<std::string>> Client::get_server_command(
    const std::string& language) {
  if (language == "cpp" || language == "c") {
    if (is_command_available("clangd")) {
      return {"clangd", {}};
    }
  } else if (language == "python") {
    if (is_command_available("basedpyright-langserver")) {
      return {"basedpyright-langserver", {"--stdio"}};
    } else if (is_command_available("pyright-langserver")) {
      return {"pyright-langserver", {"--stdio"}};
    }
  } else if (language == "markdown") {
    if (is_command_available("marksman")) {
      return {"marksman", {"server"}};
    }
  } else if (language == "html") {
    if (is_command_available("vscode-html-language-server")) {
      return {"vscode-html-language-server", {"--stdio"}};
    }
  }
  return {};
}

bool Client::is_command_available(const std::string& command) {
  const char* path_env = getenv("PATH");
  if (!path_env) return false;

  std::istringstream stream(path_env);
  std::string dir;
  while (std::getline(stream, dir, ':')) {
    std::string full_path = dir + "/" + command;
    if (access(full_path.c_str(), X_OK) == 0) {
      return true;
    }
  }
  return false;
}

bool Client::initialize_server(ServerProcess& server) {
  // Send initialize request.
  std::string request = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":)" +
                        std::to_string(getpid()) +
                        R"(,"rootUri":null,"capabilities":{}}})";

  server.write("Content-Length: " + std::to_string(request.size()) + "\r\n\r\n");
  server.write(request);

  // Read and parse the initialize response.
  try {
    JsonValue response = read_message(server);
    if (!response.is_object() || response["result"].is_null()) {
      return false;
    }
    // Server initialized successfully — we could inspect capabilities here.
  } catch (const std::exception&) {
    return false;
  }

  // Send initialized notification.
  std::string notification = R"({"jsonrpc":"2.0","method":"initialized","params":{}})";
  server.write("Content-Length: " + std::to_string(notification.size()) + "\r\n\r\n");
  server.write(notification);

  return true;
}

std::vector<SemanticToken> Client::request_semantic_tokens(
    const std::string& language, const std::string& file_path,
    const std::string& content) {
  if (!ensure_server(language)) {
    return {};
  }

  auto& server = servers_[language];

  // Send didOpen.
  std::string uri = "file://" + file_path;
  std::string did_open = R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":")" +
                         uri + R"(","languageId":")" + language + R"(","version":1,"text":")" +
                         escape_json(content) + R"("}}})";

  server->write("Content-Length: " + std::to_string(did_open.size()) + "\r\n\r\n");
  server->write(did_open);

  // Request semantic tokens.
  int request_id = next_request_id_++;
  std::string request = R"({"jsonrpc":"2.0","id":)" + std::to_string(request_id) +
                        R"(,"method":"textDocument/semanticTokens/full","params":{"textDocument":{"uri":")" +
                        uri + R"("}}})";

  server->write("Content-Length: " + std::to_string(request.size()) + "\r\n\r\n");
  server->write(request);

  // Read and parse the response.
  std::vector<SemanticToken> tokens;
  try {
    JsonValue response = read_message(*server);
    if (!response.is_object()) {
      return tokens;
    }

    const JsonValue& result = response["result"];
    if (!result.is_object() || !result["data"].is_array()) {
      return tokens;
    }

    // Decode the data array: each token is 5 integers
    // [deltaLine, deltaStartChar, length, tokenType, tokenModifiers]
    const JsonArray& data = result["data"].as_array();
    int line = 0;
    int start_char = 0;

    for (size_t i = 0; i + 4 < data.size(); i += 5) {
      int delta_line = data[i].as_int();
      int delta_start_char = data[i + 1].as_int();
      int length = data[i + 2].as_int();
      int token_type = data[i + 3].as_int();
      int token_modifiers = data[i + 4].as_int();

      line += delta_line;
      start_char = (delta_line == 0) ? (start_char + delta_start_char) : delta_start_char;

      SemanticToken token;
      token.line = line;
      token.start_char = start_char;
      token.length = length;
      token.token_type = token_type;
      token.token_modifiers = token_modifiers;
      tokens.push_back(token);
    }
  } catch (const std::exception&) {
    // Parse error — return empty tokens.
    return {};
  }

  return tokens;
}

std::string Client::escape_json(const std::string& str) {
  std::string result;
  for (char c : str) {
    switch (c) {
      case '"': result += "\\\""; break;
      case '\\': result += "\\\\"; break;
      case '\n': result += "\\n"; break;
      case '\r': result += "\\r"; break;
      case '\t': result += "\\t"; break;
      default: result += c;
    }
  }
  return result;
}

JsonValue Client::read_message(ServerProcess& server) {
  // Read Content-Length header.
  std::string header_line = server.read_line();
  if (header_line.empty() || header_line.find("Content-Length:") != 0) {
    throw std::runtime_error("LSP: expected Content-Length header");
  }

  size_t colon_pos = header_line.find(':');
  if (colon_pos == std::string::npos) {
    throw std::runtime_error("LSP: malformed Content-Length header");
  }

  std::string length_str = header_line.substr(colon_pos + 1);
  // Trim whitespace.
  length_str.erase(0, length_str.find_first_not_of(" \t"));
  length_str.erase(length_str.find_last_not_of(" \t\r\n") + 1);

  size_t content_length = std::stoul(length_str);

  // Read the blank line separator.
  server.read_line();

  // Read exactly content_length bytes (not line-by-line — JSON may be one long line).
  std::string body;
  body.reserve(content_length);
  char buffer[4096];
  while (body.size() < content_length) {
    ssize_t n = ::read(server.stdout_fd(), buffer, 
                       std::min(sizeof(buffer), content_length - body.size()));
    if (n <= 0) break;
    body.append(buffer, n);
  }

  JsonParser parser(body);
  return parser.parse();
}

std::string detect_language(const std::string& file_path) {
  size_t dot = file_path.rfind('.');
  if (dot == std::string::npos) return "text";

  std::string ext = file_path.substr(dot + 1);
  if (ext == "c" || ext == "cpp" || ext == "cxx" || ext == "cc" ||
      ext == "h" || ext == "hpp" || ext == "hxx") {
    return "cpp";
  } else if (ext == "py") {
    return "python";
  } else if (ext == "md" || ext == "markdown") {
    return "markdown";
  } else if (ext == "html" || ext == "htm") {
    return "html";
  }
  return "text";
}

}  // namespace fkcpp::lsp