#include "shared/text_token_utils.h"

#include <cassert>
#include <cstdio>
#include <cstring>

typedef unsigned char u8;

// Every page token and how many words follow it. test_text_token_utils.sh
// checks that this list names each token in text_token_constants.h, so a new
// token cannot be added without saying whether it carries a payload.
struct Token { const char *name; uint32_t value; unsigned payload; };
#define TOKEN(name, payload) {#name, name, payload}
static const Token kTokens[] = {
#include "text_token_list.inc"
};

int main() {
  for (const Token &token : kTokens) {
    if (text_token_utils::PayloadWords(token.value) != token.payload) {
      fprintf(stderr, "FAIL: %s payload\n", token.name);
      return 1;
    }
    for (const Token &other : kTokens)
      assert((&other == &token || other.value != token.value) &&
             "two tokens share one value");
  }
  const uint32_t page[] = {'a', TEXT_LINK_START, TEXT_IMAGE, 'b',
                           TEXT_HR_BOUNDS, 1, 2, 'c', TEXT_HR_BOUNDS, 9};
  const int expected[] = {0, 1, 3, 4, 7, 8, 10};
  int at = 0;
  for (int want : expected) {
    assert(at == want && "payload words must not be visited");
    if (at < 10)
      at = text_token_utils::NextToken(page, 10, at);
  }
  // A page cut inside a payload ends the walk instead of reading past it.
  assert(text_token_utils::NextToken(page, (size_t)2, (size_t)1) == 2);
  puts("text tokens: payload list complete and walks stay in bounds");
}
