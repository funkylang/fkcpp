// fkcpp-lsp — Language Server Protocol client for local-first tools.
//
// The LSP client manages language server processes, handles JSON-RPC
// communication over stdio, and provides semantic intelligence (highlighting,
// go-to-definition, hover) to editors and viewers. The "no editing" constraint
// in consumers like dview means we skip incremental parsing — files are static
// between reloads, so the lifecycle is simple: didOpen once, request tokens,
// cache, invalidate on reload.

#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <fkcpp/lsp/json.hpp>

namespace fkcpp::lsp {

// A semantic token from the language server.
struct SemanticToken {
  int line;           // 0-based line number
  int start_char;     // 0-based character offset
  int length;         // token length in characters
  int token_type;     // semantic token type index into the server's legend
  int token_modifiers; // bitmask of modifiers (declaration, definition, etc.)
};

// Manages a language server process.
class ServerProcess {
public:
  ServerProcess(const std::string& command, const std::vector<std::string>& args);
  ~ServerProcess();

  bool start();
  void stop();
  bool is_running() const { return running_; }

  bool write(const std::string& data);
  std::string read_line();

  // Expose stdout_fd_ for polling before reads (a silent server must not
  // block the caller forever).
  int stdout_fd() const { return stdout_fd_; }

private:
  std::string command_;
  std::vector<std::string> args_;
  pid_t pid_;
  int stdin_fd_;
  int stdout_fd_;
  int stderr_fd_;
  bool running_;
};

// LSP client — manages servers and provides semantic intelligence.
class Client {
public:
  Client();
  ~Client();

  // Ensure a server is running for the given language. Returns true on success.
  bool ensure_server(const std::string& language);

  // Request semantic tokens for a file. Returns empty vector if no server
  // available or the request fails/times out — callers degrade to plain text.
  std::vector<SemanticToken> request_semantic_tokens(
      const std::string& language, const std::string& file_path,
      const std::string& content);

  // The server's semantic-token type legend (names by type index, from the
  // initialize response). Empty when the server provided no legend — apps
  // must then NOT interpret token_type indices (LSP: without a legend the
  // types are uninterpretable).
  const std::vector<std::string>& token_legend(const std::string& language) const;

  // Read and parse the next JSON-RPC message from a server.
  // Returns the parsed JSON value, or throws on error.
  JsonValue read_message(ServerProcess& server);

private:
  std::map<std::string, std::unique_ptr<ServerProcess>> servers_;
  std::map<std::string, std::vector<std::string>> legends_;
  int next_request_id_;

  std::pair<std::string, std::vector<std::string>> get_server_command(
      const std::string& language);
  bool is_command_available(const std::string& command);
  bool initialize_server(ServerProcess& server, const std::string& language);
  // Read messages until the response with `request_id` arrives, skipping
  // notifications and other responses (clangd publishes diagnostics between
  // didOpen and the token answer). Bounded — a budget of skipped messages
  // throws instead of looping forever.
  JsonValue read_response(ServerProcess& server, int request_id);
  // True when the server's stdout has data within `timeout_ms`.
  static bool wait_readable(ServerProcess& server, int timeout_ms);
  std::string escape_json(const std::string& str);
};

// Detect language from file extension.
std::string detect_language(const std::string& file_path);

}  // namespace fkcpp::lsp