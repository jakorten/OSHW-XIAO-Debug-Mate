#ifndef CURRENT_COMMAND_H
#define CURRENT_COMMAND_H

class Adafruit_INA228;

// Which chip the vendor command reads.
//
// Called once, after the chip has been started: until it is, the command answers that there is no
// chip rather than reading through a null pointer. See `CurrentCommand.cpp` for what the command
// answers and why it is a vendor command rather than a line over the USB serial.
void currentCommandUses(Adafruit_INA228 *chip);

#endif
