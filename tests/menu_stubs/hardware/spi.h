#pragma once
inline int spi1=1;
inline bool fake_spi_wire_busy=false;
inline bool spi_is_busy(int){return fake_spi_wire_busy;}
