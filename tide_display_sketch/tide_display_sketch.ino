//TO DO
//check all delays and make sure make sense
//add screen display to its own function
//check tide checking functions and figure out exactly what they are doing
//add funcs and code to loop to include current tide level, etc
//eventually include plotting

#include <U8g2lib.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <time.h>

// Replace with your network credentials
const char* ssid = "mugs only";
const char* password = "imthirsty";



//////////////////////////////////////////////
//SETUP FOR API TIDE GRABBING
// NOAA API settings
const char* noaa_host = "https://api.tidesandcurrents.noaa.gov";
const int station_id = 9412110;  // Port San Luis (change as needed)

// Struct to hold tide prediction data
struct TidePrediction {
  char time[20];      // "YYYY-MM-DD HH:MM"
  float level;        // Tide height in feet
  char type;          // 'H' for high, 'L' for low
};


// Arrays to store predictions
#define MAX_PREDICTIONS 48
TidePrediction predictions[MAX_PREDICTIONS];
int prediction_count = 0;




// Initialize the display with I2C interface
// ESP32 default I2C: GPIO 21 (SDA), GPIO 22 (SCL)
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* clock=*/ 22, /* data=*/ 21, /* reset=*/ U8X8_PIN_NONE);

void setup(void) {
  Serial.begin(115200);
  delay(500);


  //initalize wifi
  Serial.println("\n\nStarting WiFi connection...");

  // Connect to WiFi
  connectToWiFi();

  
  //Configure time
  
  
  /*
  // Connect to WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  
  // Wait for connection
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nFailed to connect to WiFi");
  }

  */

  
  // Initialize I2C and display
  Wire.begin(21, 22);  // SDA=21, SCL=22
  u8g2.begin();
  
  Serial.println("Display initialized!");
}



//////////////////////////////////////////////////////////////////////////
//Connect to wifi
void connectToWiFi() {
  Serial.print("Connecting to WiFi: ");
  Serial.println(ssid);
  
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nFailed to connect to WiFi");
  }
}





//////////////////////////////////////////////////////////////////////
//FUNCS TO GET TIDE DATA
void fetchTideData() {
  Serial.println("\nFetching tide data from NOAA...");
  
  // Build the API request
  HTTPClient http;
  
  // Get current date
  time_t now = time(nullptr);
  struct tm* timeinfo = localtime(&now);
  
  char begin_date[9];
  char end_date[9];
  strftime(begin_date, sizeof(begin_date), "%Y%m%d", timeinfo);
  
  // End date is next day
  timeinfo->tm_mday += 1;
  mktime(timeinfo);
  strftime(end_date, sizeof(end_date), "%Y%m%d", timeinfo);
  
  // Build URL with parameters
  String url = String(noaa_host) + "/api/prod/datagetter?station=" + station_id +
               "&begin_date=" + begin_date + "&end_date=" + end_date +
               "&product=predictions&interval=hilo&datum=MLLW&time_zone=lst_ldt&units=english&format=xml";
  
  Serial.print("URL: ");
  Serial.println(url);
  
  http.begin(url);
  int httpCode = http.GET();
  
  if (httpCode == 200) {
    String payload = http.getString();
    parseXMLTides(payload);
    Serial.print("Successfully fetched ");
    Serial.print(prediction_count);
    Serial.println(" tide predictions");
  } else {
    Serial.print("HTTP Error: ");
    Serial.println(httpCode);
  }
  
  http.end();
}

void parseXMLTides(String xml) {
  prediction_count = 0;
  
  // Simple XML parsing - look for <pr> tags
  int pos = 0;
  while (pos < xml.length() && prediction_count < MAX_PREDICTIONS) {
    // Find next <pr tag
    int start = xml.indexOf("<pr", pos);
    if (start == -1) break;
    
    int end = xml.indexOf(">", start);
    if (end == -1) break;
    
    // Extract attributes
    String tag = xml.substring(start, end);
    
    // Parse t (time) attribute
    int t_start = tag.indexOf("t=\"");
    if (t_start != -1) {
      t_start += 3; // Advance past t="
      int t_end = tag.indexOf("\"", t_start);
      if (t_end != -1) {
        String time_str = tag.substring(t_start, t_end);
        time_str.toCharArray(predictions[prediction_count].time, sizeof(predictions[prediction_count].time));
      }
    }
    
    // Parse v (value/level) attribute
    int v_pos = tag.indexOf("v=\"");
    if (v_pos != -1) {
      int v_end = tag.indexOf("\"", v_pos + 3);
      String value_str = tag.substring(v_pos + 3, v_end);
      predictions[prediction_count].level = value_str.toFloat();
    }
    
    // Parse type attribute
    int type_pos = tag.indexOf("type=\"");
    if (type_pos != -1) {
      predictions[prediction_count].type = tag.charAt(type_pos + 6);
    }
    
    prediction_count++;
    pos = end + 1;
  }
}



void displayNextTides() {
  Serial.println("\n========== NEXT TIDES ==========");
  
  time_t now = time(nullptr);
  
  TidePrediction* next_high = nullptr;
  TidePrediction* next_low = nullptr;
  
  // Find next high and low tides
  for (int i = 0; i < prediction_count; i++) {
    // Convert time string to comparable format (simple string comparison works for ISO format)
    // Format actual current time into an ISO string
    char now_str[20];
    struct tm* timeinfo = localtime(&now);
    strftime(now_str, sizeof(now_str), "%Y-%m-%d %H:%M", timeinfo);

    // Compare against current time
    if (strcmp(predictions[i].time, now_str) >= 0) {
      if (predictions[i].type == 'H' && next_high == nullptr) {
        next_high = &predictions[i];
      }
      if (predictions[i].type == 'L' && next_low == nullptr) {
        next_low = &predictions[i];
      }
      
      if (next_high && next_low) break;
    }
  }




////////////////////////////////////////////
//NEED TO MOVE THIS OUTSIDE OF FUNCTION TO LOOP
//OR INCLUDE OWN FUNCTION TO PRINT TIDE TO SCREEN
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_ncenB08_tr);  // Nice centered font
  u8g2.drawStr(15, 20, "Next High Tide");
  u8g2.drawStr(15, 40, next_high->time);
  
  //format and draw level
  char level_str[16];
  snprintf(level_str, sizeof(level_str), "%.1f ft", next_high->level); // e.g., "5.8 ft"
  u8g2.drawStr(15, 60, level_str);
  
  u8g2.sendBuffer();
  delay(5000);  // Wait 5 seconds

////////////////////////////////////////////////
  



  // Display results
  if (next_high) {
    Serial.print("Next HIGH TIDE: ");
    Serial.print(next_high->time);
    Serial.print(" - ");
    Serial.print(next_high->level);
    Serial.println(" ft");
  }
  
  if (next_low) {
    Serial.print("Next LOW TIDE:  ");
    Serial.print(next_low->time);
    Serial.print(" - ");
    Serial.print(next_low->level);
    Serial.println(" ft");
  }
  
  Serial.println("================================\n");
}










void loop(void) {
  //Configure time via wifi
  configTime(-18000, 3600, "pool.ntp.org", "time.nist.gov");

  Serial.print("Syncing NTP time");
  struct tm timeinfo;
  while (!getLocalTime(&timeinfo)) {
    Serial.print(".");
    delay(500);
  }
  Serial.println("\nTime synced successfully!");
  
  
  // Clear the display
  u8g2.clearBuffer();
  
  // Draw a welcome message
  u8g2.setFont(u8g2_font_ncenB08_tr);  // Nice centered font
  u8g2.drawStr(15, 20, "Hello ESP32!");
  
  // Draw a smaller subtitle
  u8g2.setFont(u8g2_font_5x7_tr);
  u8g2.drawStr(20, 35, "GME12864 Display");
  
  // Draw a simple rectangle
  u8g2.drawBox(10, 45, 100, 15);  // Filled rectangle
  
  // Draw text over the rectangle (inverted)
  u8g2.setFont(u8g2_font_ncenB08_tr);
  u8g2.setDrawColor(0);  // Black text on white box
  u8g2.drawStr(35, 55, "Working!");
  u8g2.setDrawColor(1);  // Reset to white
  
  // Send buffer to display
  u8g2.sendBuffer();
  
  delay(2000);  // Wait 2 seconds


  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_ncenB08_tr);  // Nice centered font
  u8g2.drawStr(15, 20, "Fetching tides...");
  u8g2.sendBuffer();
  
  
  delay(2000);


  
  fetchTideData();
  displayNextTides();
  


  
  delay(60000);  // 1 minute




/*
  // Check if still connected
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi still connected");
  } else {
    Serial.println("WiFi disconnected!");
  }
  
  delay(60000);  // Check every 10 seconds

*/
}