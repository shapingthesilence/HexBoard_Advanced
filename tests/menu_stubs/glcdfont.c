// Known symbols: '+' is a lone dot and '!' a real mark. They check that the Orbit
// letters and numbers leave the base font's punctuation intact.
struct MenuTestFont {
  constexpr unsigned char operator[](unsigned index) const { return index == '+' * 5 ? 1 : index == '!' * 5 + 2 ? 0x5F : 0; }
};
static constexpr MenuTestFont font{};
