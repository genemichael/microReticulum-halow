// SPDX-License-Identifier: GPL-3.0-or-later
// The board seen as an RNode over Bluetooth LE. See RnodeBle.cpp.
#pragma once
#include <microReticulum/Interface.h>
#include <stddef.h>

// The interface to register with Transport, or nullptr when the image has no Bluetooth (CONFIG_RNS_BLE_RNODE off).
RNS::InterfaceImpl* rnode_ble_create();
// One line of counters for the status line. Empty when the image has no Bluetooth.
void rnode_ble_status(char* out, size_t max);
