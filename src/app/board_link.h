#pragma once
#include <Arduino.h>
#include "../scanner/hall_scanner.h"
namespace BoardLink {
enum class Role { Off,Receiver,Peer };
void setRole(Role role);
void publish(const HallVelocityEvent& event);
void service();
void printStatus(Stream& out);
}
