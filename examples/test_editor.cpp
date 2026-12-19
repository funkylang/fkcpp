#include "fkcpp/editor.hpp"
#include "fkcpp/keys.hpp"
#include <iostream>
#include <string>

using namespace fkcpp::term;

void print_test_result(const std::string& test_name, bool passed) {
  std::cout << (passed ? "PASS" : "FAIL") << ": " << test_name << std::endl;
}

// Feed one key event to the editor — handle_key takes a pointer (the event
// system's dispatch shape), so tests need a named object to point at.
bool press(WordWrapEditor& editor, const KeyEvent& key) {
  return editor.handle_key(&key);
}

void print_editor_state(const WordWrapEditor& editor) {
  std::cout << "  Lines: " << editor.lines().size() << std::endl;
  std::cout << "  Cursor: (" << editor.cursor_column << ", "
            << editor.cursor_line << ")" << std::endl;
  for (size_t i = 0; i < editor.lines().size(); ++i) {
    const auto& line = editor.lines()[i];
    std::string text_utf8;
    for (char32_t code_point : line.text) {
      if (code_point < 128)
        text_utf8 += static_cast<char>(code_point);
      else
        text_utf8 += "<?>";  // Simplified for test output
    }
    std::cout << "  [" << i << "] " << text_utf8
              << (line.is_continuation_line ? " (cont)" : "") << std::endl;
  }
}

int main() {
  int tests_passed = 0;
  int tests_failed = 0;

  // Test 1: Basic construction
  {
    WordWrapEditor editor(80);
    bool test1 = editor.lines().size() == 1 && editor.lines()[0].text.empty();
    std::cout << "\nTest 1: Basic construction" << std::endl;
    print_test_result("Editor created with one empty line", test1);
    if (test1)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 2: Insert character
  {
    WordWrapEditor editor(80);
    press(editor, KeyEvent(U'h'));
    press(editor, KeyEvent(U'i'));

    bool test2 = editor.text().size() == 2 && editor.cursor_column == 2 &&
                 editor.cursor_line == 0;
    std::cout << "\nTest 2: Insert characters" << std::endl;
    print_test_result("Inserted 'hi' with cursor at end", test2);
    if (test2)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 3: Cursor movement right
  {
    WordWrapEditor editor(80);
    press(editor, KeyEvent(U'a'));

    int old_x = editor.cursor_column;
    press(editor, KeyEvent(KC::CURSOR_RIGHT));

    bool test3 = editor.cursor_column == old_x + 1;
    std::cout << "\nTest 3: Cursor right" << std::endl;
    print_test_result("Cursor moved right", test3);
    if (test3)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 4: Delete left (backspace)
  {
    WordWrapEditor editor(80);
    press(editor, KeyEvent(U'a'));

    std::cout << "\nTest 4: Delete left" << std::endl;
    std::cout << "  After 'a': text.size=" << editor.text().size()
              << ", cursor=(" << editor.cursor_column << ","
              << editor.cursor_line << ")" << std::endl;

    size_t before_size = editor.text().size();
    bool changed = press(editor, KeyEvent(KC::BACKSPACE));

    std::cout << "  After backspace: text.size=" << editor.text().size()
              << ", changed=" << (changed ? "true" : "false") << std::endl;

    bool test4 = editor.text().size() == before_size - 1;
    print_test_result("Backspace deleted character", test4);
    if (test4)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 5: New line insertion
  {
    WordWrapEditor editor(80);
    press(editor, KeyEvent(U'a'));

    size_t before_lines = editor.lines().size();
    press(editor, KeyEvent(KC::RETURN));

    bool test5 = editor.lines().size() > before_lines;
    std::cout << "\nTest 5: Insert newline" << std::endl;
    print_test_result("New line created", test5);
    if (test5)
      tests_passed++;
    else
      tests_failed++;
  }

  std::cout << "\n====================================" << std::endl;
  std::cout << "Total: " << (tests_passed + tests_failed) << " tests"
            << std::endl;
  std::cout << "Passed: " << tests_passed << std::endl;
  std::cout << "Failed: " << tests_failed << std::endl;

  return tests_failed > 0;
}
