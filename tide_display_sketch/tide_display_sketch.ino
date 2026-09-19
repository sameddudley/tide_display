//TO DO
//Current tide level is wrong
//Find other bugs
//Add e-ink plotting
//Need functions for partial refresh and full refresh
//funcs for printing current level, graph, etc

#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <time.h>
#include <GxEPD2_BW.h>
#include <SPI.h>
#include <vector>

// Initialize wifi credentials
const char* ssid = "mugs only";
const char* password = "imthirsty";

//Set up E-ink display
GxEPD2_BW<GxEPD2_750_T7, GxEPD2_750_T7::HEIGHT> display(GxEPD2_750_T7(15, 27, 26, 25));

//initalize tracker for periodically syncing time
unsigned long lastNTPSync = 0;
const unsigned long NTP_SYNC_INTERVAL = 3600000;  // 1 hour in milliseconds


///=========================== Tide data structures and parameters ===========================//

// Structure for holding levels and times of predictions (nested within TideData)
struct TidePrediction {
    time_t timestamp;  // ← Time is HERE
    float level;       // Water level in feet
};

// Structure for storing high and low tides (nested within TideData)
struct HighLowTide {
    time_t timestamp;
    float level;
};

// Structure returned from the fetch function
struct TideData {
    std::vector<TidePrediction> predictions;  // All 10-min interval predictions for next 16 hours
    HighLowTide nextHigh;
    HighLowTide nextLow;
    float currentLevel;  // NEW
    bool isRising;       // NEW (true = rising, false = dropping)
    bool valid;  // Whether data was successfully fetched
};

 
const char* noaa_host = "https://api.tidesandcurrents.noaa.gov";
const int station_id = 9412110;  // Port San Luis
const int forecast_hours = 16;




void setup(void) {
  //Connect to screen
  SPI.begin(13, 19, 14, 15);
  display.init(115200);  // baud rate
  
  //connect to serial
  Serial.begin(115200);
  delay(500);

  //initalize and connect to wifi
  Serial.println("\n\nStarting WiFi connection...");
  connectToWiFi();


  // Initial time sync
  configTime(-8 * 3600, 1 * 3600, "pool.ntp.org", "time.nist.gov");
  Serial.print("Syncing NTP time");
  struct tm timeinfo;
  while (!getLocalTime(&timeinfo)) {
    Serial.print(".");
    delay(500);
  }
  Serial.println("\nTime synced!");
  lastNTPSync = millis();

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


////////////////////////////////////////////////////////////
//CODE FOR FETCHING AND DEALING WITH TIDE DATA
//////////////////////////////////////////////////////////

/**
 * Parse XML response and populate predictions vector
 * Returns: true if parsing successful
 */
bool parseXMLAndExtractTides(const String& xml, TideData& result) {
    int pos = 0;
    while ((pos = xml.indexOf("<pr ", pos)) != -1) {
        int end = xml.indexOf('>', pos);
        if (end == -1) break;
        String tag = xml.substring(pos, end);
        pos = end;

        time_t timestamp = parseNoaaTime(getAttr(tag, "t"));
        float level      = getAttr(tag, "v").toFloat();

        result.predictions.push_back({timestamp, level});
    }
    return result.predictions.size() > 0;
}



// Find the next upcoming high and low tide from the NOAA hilo XML
void parseHighLowFromXML(const String& xml, TideData& result) {
  time_t now = time(nullptr);
  int pos = 0;

  while ((pos = xml.indexOf("<pr ", pos)) != -1) {
    int end = xml.indexOf('>', pos);
    if (end == -1) break;
    String tag = xml.substring(pos, end);
    pos = end;

    time_t t = parseNoaaTime(getAttr(tag, "t"));
    if (t <= now) continue;                    // already happened, skip

    String type = getAttr(tag, "type");
    float level = getAttr(tag, "v").toFloat();

    if (type == "H" && result.nextHigh.timestamp == 0)      result.nextHigh = {t, level};
    else if (type == "L" && result.nextLow.timestamp == 0)  result.nextLow  = {t, level};

    if (result.nextHigh.timestamp && result.nextLow.timestamp) break;  // got both
  }
}



// Get the value of an attribute (e.g. t="...") from a single XML tag
String getAttr(const String& tag, const char* name) {
  String key = String(" ") + name + "=\"";
  int start = tag.indexOf(key);
  if (start < 0) return "";
  start += key.length();
  return tag.substring(start, tag.indexOf('"', start));
}

// Convert NOAA's "2026-09-15 01:33" (local time) into a time_t
time_t parseNoaaTime(const String& s) {
  struct tm ti = {};
  sscanf(s.c_str(), "%d-%d-%d %d:%d",
         &ti.tm_year, &ti.tm_mon, &ti.tm_mday, &ti.tm_hour, &ti.tm_min);
  ti.tm_year -= 1900;
  ti.tm_mon  -= 1;
  ti.tm_isdst = -1;
  return mktime(&ti);
}

// Format a time_t as "9:05 AM" (local time, no leading zero on the hour)
String formatTime12h(time_t t) {
  if (t == 0) return "--:--";          // tide was never populated
  struct tm ti;
  localtime_r(&t, &ti);
  int hour12 = ti.tm_hour % 12;
  if (hour12 == 0) hour12 = 12;
  char buf[12];
  snprintf(buf, sizeof(buf), "%d:%02d %s", hour12, ti.tm_min, ti.tm_hour >= 12 ? "PM" : "AM");
  return String(buf);
}


/**
 * Fetch tide data with single API call and extract high/low tides
 * Returns: TideData struct containing predictions and next high/low tides
 */
TideData fetchAndParseTideData() {
    TideData result = {{}, {0, 0}, {0, 0}, 0.0, false, false};
    
    Serial.println("\n=== Fetching tide predictions from NOAA ===");
    
    // Build URL with parameters
    time_t now = time(nullptr);
    struct tm* timeinfo = localtime(&now);
    
    char begin_date[9];
    char end_date[9];
    strftime(begin_date, sizeof(begin_date), "%Y%m%d", timeinfo);
    
    // Add forecast hours to end date
    time_t end_time = now + (forecast_hours * 3600);
    struct tm* end_timeinfo = localtime(&end_time);
    strftime(end_date, sizeof(end_date), "%Y%m%d", end_timeinfo);
    
    String url = String(noaa_host) + "/api/prod/datagetter?station=" + station_id +
                 "&begin_date=" + begin_date + "&end_date=" + end_date +
                 "&product=predictions&interval=10&datum=STND&time_zone=lst_ldt&units=english&format=xml";
    
    Serial.print("URL: ");
    Serial.println(url);
    
    HTTPClient http;
    http.begin(url);
    int httpCode = http.GET();
    
    if (httpCode != 200) {
        Serial.print("HTTP Error: ");
        Serial.println(httpCode);
        http.end();
        return result;
    }
    
    String payload = http.getString();

    
    // Parse XML and extract predictions
    if (!parseXMLAndExtractTides(payload, result)) {
        Serial.println("Failed to parse tide data");
        return result;
    }
    
    Serial.print("Successfully fetched ");
    Serial.print(result.predictions.size());
    Serial.println(" tide predictions");

    //Find current level and if it is falling or dropping
    for (size_t i = 0; i < result.predictions.size() - 1; i++) {
        if (result.predictions[i].timestamp <= now && 
            result.predictions[i + 1].timestamp > now) {
            result.currentLevel = result.predictions[i].level;
            result.isRising = result.predictions[i + 1].level > result.predictions[i].level;
            break;
        }
    }


    //=============Second API call for HiLo====================//
    String hilo_url = String(noaa_host) + "/api/prod/datagetter?station=" + station_id +
                      "&begin_date=" + begin_date + "&end_date=" + end_date +
                      "&product=predictions&interval=hilo&datum=STND&time_zone=lst_ldt&units=english&format=xml";
    
    http.begin(hilo_url);  // Reuse same http object
    int hiloCode = http.GET();
    
    if (hiloCode == 200) {
        String hilo_payload = http.getString();
        parseHighLowFromXML(hilo_payload, result);
    }
    http.end();

    
    result.valid = true;
    return result;
}


//======================Drawing on E-ink display functions=================================//
//Add code here
void drawCurrentTide(const TideData& tideData){
  //Display on E-ink
  display.setFullWindow();
  display.firstPage();
  
  do {
    // Draw all your graphics here
    display.setTextColor(GxEPD_BLACK);
    display.setTextSize(3);
    display.setCursor(100, 200);
    display.print("Current tide level");
    display.setCursor(100, 400);
    display.print(tideData.currentLevel);

  } while (display.nextPage());


}



void loop(void) {
  // Resync time every hour to account for clock drift
  if (millis() - lastNTPSync > NTP_SYNC_INTERVAL) {
    Serial.println("Resyncing NTP...");
    configTime(-8 * 3600, 1 * 3600, "pool.ntp.org", "time.nist.gov");
    lastNTPSync = millis();
  }
  
  //get tide data
  TideData tideData = fetchAndParseTideData();


  //Display on E-ink
  display.setFullWindow();
  display.firstPage();
  
  do {
    // Draw all your graphics here
    display.setTextColor(GxEPD_BLACK);
    display.setTextSize(3);
    display.setCursor(400, 200);
    display.print(formatTime12h(tideData.nextHigh.timestamp));

    display.setCursor(400, 270);
    display.print(formatTime12h(tideData.nextLow.timestamp));


  } while (display.nextPage());

  drawCurrentTide(tideData);

  delay(300000);  // Wait 5 minutes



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