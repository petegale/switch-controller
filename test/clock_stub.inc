LogOut Log;
size_t LogOut::write(uint8_t) { return 1; }
size_t LogOut::write(const uint8_t *, size_t n) { return n; }
void board_rtc_write(uint32_t) {}
