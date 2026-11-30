#pragma once

// Starts the status display (on-board ST7735S TFT) in its own low-priority
// task. Call from setup() after spotWelderBegin().
void displayBegin();
