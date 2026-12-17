// A single known symbol to check that the Orbit letters and numbers
// leave the base font's punctuation intact.
struct MenuTestFont {
  constexpr unsigned char operator[](unsigned index) const { return index == '+' * 5 ? 1 : 0; }
};
static constexpr MenuTestFont font{};
