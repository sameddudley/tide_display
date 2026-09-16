#include <GxEPD2_BW.h>
#include <SPI.h>


// Constructor for your specific display (varies by model)
// Example for common 7.5" display:
GxEPD2_BW<GxEPD2_750_T7, GxEPD2_750_T7::HEIGHT> display(GxEPD2_750_T7(15, 27, 26, 25));

void setup() {
  SPI.begin(13, 19, 14, 15);
  display.init(115200);  // baud rate
}

void loop() {
  display.setFullWindow();
  display.firstPage();
  
  do {
    // Draw all your graphics here
    display.setTextColor(GxEPD_BLACK);
    display.setCursor(400, 270);
    display.println("Hello World!");
  } while (display.nextPage());
  
  delay(100000);  // Wait before next update
}