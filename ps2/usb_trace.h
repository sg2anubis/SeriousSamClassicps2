#pragma once

enum class TraceDestination { Usb, MemoryCard, WriteFailed };
TraceDestination StartUsbTrace();
