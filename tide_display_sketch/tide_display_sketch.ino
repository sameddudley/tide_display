//TO DO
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
    // Simple XML parser - look for <pr t="..." v="..."/> tags
    // Note: This is a simplified parser for the specific NOAA format
    
    int start = 0;
    while ((start = xml.indexOf("<pr ", start)) != -1) {
        // Extract timestamp
        int t_start = xml.indexOf("t=\"", start) + 3;
        int t_end = xml.indexOf("\"", t_start);
        String time_str = xml.substring(t_start, t_end);
        
        // Extract value
        int v_start = xml.indexOf("v=\"", start) + 3;
        int v_end = xml.indexOf("\"", v_start);
        String value_str = xml.substring(v_start, v_end);
        
        // Convert time string to timestamp (format: "2026-09-15 01:33")
        struct tm timeinfo = {};
        sscanf(time_str.c_str(), "%d-%d-%d %d:%d", 
               &timeinfo.tm_year, &timeinfo.tm_mon, &timeinfo.tm_mday,
               &timeinfo.tm_hour, &timeinfo.tm_min);
        timeinfo.tm_year -= 1900;  // Years since 1900
        timeinfo.tm_mon -= 1;      // Months are 0-11
        timeinfo.tm_sec = 0;
        
        time_t timestamp = mktime(&timeinfo);
        float level = value_str.toFloat();
        
        result.predictions.push_back({timestamp, level});
        
        start = t_end;
    }
    
    return result.predictions.size() > 0;
}



//Find next high and low tides by analyzing slope changes
void parseHighLowFromXML(const String& xml, TideData& result) {
    for (char type : {'H', 'L'}) {
        String typeStr = String("type=\"") + type + "\"";
        int pos = xml.indexOf(typeStr);
        if (pos > 0) {
            int t_idx = xml.lastIndexOf("t=\"", pos) + 3, v_idx = xml.lastIndexOf("v=\"", pos) + 3;
            struct tm ti = {}; sscanf(xml.substring(t_idx, xml.indexOf("\"", t_idx)).c_str(), "%d-%d-%d %d:%d", &ti.tm_year, &ti.tm_mon, &ti.tm_mday, &ti.tm_hour, &ti.tm_min);
            ti.tm_year -= 1900; ti.tm_mon -= 1;
            HighLowTide tide = {mktime(&ti), xml.substring(v_idx, xml.indexOf("\"", v_idx)).toFloat()};
            if (type == 'H') result.nextHigh = tide; else result.nextLow = tide;
        }
    }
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
    display.print(tideData.nextHigh.timestamp);

    display.setCursor(400, 270);
    display.print(tideData.nextLow.timestamp);


  } while (display.nextPage());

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