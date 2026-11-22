// Verify umbrella inclusion with the same keyword macros Qt provides.
#define slots
#define signals public
#define emit
#include <iiGUI>
#if !defined(slots) || !defined(signals) || !defined(emit)
#error "iiGUI must restore the consuming application's Qt keyword macros"
#endif
int main() { return 0; }
