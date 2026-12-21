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

  // Test 6: BACKSPACE at a paragraph head joins with the paragraph above
  // (pyterm parity: test_delete_left_at_line_start_joins_previous).
  {
    WordWrapEditor editor(10);
    editor.set_text(U"abc\ndef");
    editor.cursor_column = 0;
    editor.cursor_line = 1;  // head of "def"

    bool changed = press(editor, KeyEvent(KC::BACKSPACE));

    bool test6 = changed && to_text(editor.lines()) == U"abcdef" &&
                 editor.cursor_column == 3 && editor.cursor_line == 0;
    std::cout << "\nTest 6: Join with previous on BACKSPACE at head"
              << std::endl;
    print_test_result("abc+def -> abcdef, cursor at join point (3,0)", test6);
    if (test6)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 7: DELETE at a paragraph end joins the next paragraph up
  // (pyterm parity: test_delete_right_at_line_end_joins_next).
  {
    WordWrapEditor editor(10);
    editor.set_text(U"abc\ndef");
    editor.cursor_column = 3;  // end of "abc"
    editor.cursor_line = 0;

    bool changed = press(editor, KeyEvent(KC::DELETE));

    bool test7 = changed && to_text(editor.lines()) == U"abcdef" &&
                 editor.cursor_column == 3 && editor.cursor_line == 0;
    std::cout << "\nTest 7: Join with next on DELETE at end" << std::endl;
    print_test_result("abc+def -> abcdef, cursor stays at (3,0)", test7);
    if (test7)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 8: joining rewraps the combined text as one paragraph, across
  // already-wrapped paragraphs (pyterm parity:
  // test_join_across_wrapped_paragraphs).
  {
    WordWrapEditor editor(5);
    editor.set_text(U"aaa bbb\nccc ddd");  // wraps to aaa/bbb/ccc/ddd
    editor.cursor_column = 0;
    editor.cursor_line = 2;  // head of "ccc"

    bool changed = press(editor, KeyEvent(KC::BACKSPACE));

    bool test8 = changed && to_text(editor.lines()) == U"aaa bbbccc ddd";
    std::cout << "\nTest 8: Join across wrapped paragraphs" << std::endl;
    print_test_result("combined text rewraps as one paragraph", test8);
    if (test8)
      tests_passed++;
    else
      tests_failed++;
  }

  // Test 9: document boundaries stay no-ops — DELETE at the last line's
  // end and BACKSPACE at the very first line (pyterm parity:
  // test_delete_right_at_document_end_is_noop + the par_y==0 guard).
  {
    WordWrapEditor editor(10);
    editor.set_text(U"abc\ndef");

    editor.cursor_column = 3;  // end of the last line "def"
    editor.cursor_line = 1;
    bool changed_at_end = press(editor, KeyEvent(KC::DELETE));

    editor.cursor_column = 0;  // head of the first line "abc"
    editor.cursor_line = 0;
    bool changed_at_start = press(editor, KeyEvent(KC::BACKSPACE));

    bool test9 = !changed_at_end && !changed_at_start &&
                 to_text(editor.lines()) == U"abc\ndef";
    std::cout << "\nTest 9: Document boundaries are no-ops" << std::endl;
    print_test_result("DELETE at doc end / BACKSPACE at doc start: false",
                      test9);
    if (test9)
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
