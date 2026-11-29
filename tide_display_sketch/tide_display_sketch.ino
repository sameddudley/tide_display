//TO DO
//Testing and validation that it is working properly

#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <time.h>
#include <GxEPD2_BW.h>
#include <SPI.h>
#include <vector>

// Initialize wifi credentials
const char* ssid = "Mugs only";
const char* password = "imthirsty";

//Set up E-ink display
GxEPD2_BW<GxEPD2_750_T7, GxEPD2_750_T7::HEIGHT> display(GxEPD2_750_T7(15, 27, 26, 25));

//initalize tracker for periodically syncing time
unsigned long lastNTPSync = 0;
const unsigned long NTP_SYNC_INTERVAL = 3600000;  // 1 hour in milliseconds

//params for e-ink screen refresh
const int FULL_REFRESH_EVERY = 15;    // in minutes (one pass = one minute)
int passCount = 0;
const int RIBBON_H = 32;
const int LEFT_X = 0, LEFT_Y = RIBBON_H, LEFT_W = 290, LEFT_H = 480 - RIBBON_H;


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
    float currentLevel;
    bool isRising;       //(true = rising, false = dropping)
    time_t next3ftCrossing;   // NEW: when the tide next passes 3ft, either direction (0 = not found)
    bool valid;  //Whether data was successfully fetched
};

//Declare global variable so that drawing can see it
TideData tideData;
 
const char* noaa_host = "https://api.tidesandcurrents.noaa.gov";
const int station_id = 9412110;  // Port San Luis
const int forecast_hours = 16;
const float THRESHOLD_LEVEL_FT = 3.0f;

//==========================E-ink helper functions and variables==========================/

// Graph area on the right side of the screen
const int GRAPH_X0 = LEFT_W + 10;      // left edge
const int GRAPH_X1 = 800 - 70;         // right edge
const int GRAPH_Y0 = RIBBON_H + 20;    // top (clear of the ribbon)
const int GRAPH_Y1 = 480 - 100;        // bottom of the curve area

// Everything needed to convert (time, level) -> pixels
struct GraphScale {
  time_t t0, t1;       // time window shown on the x-axis
  float minL, maxL;    // level range shown on the y-axis
};

GraphScale makeGraphScale(const TideData& d) {
  GraphScale g;
  g.t0 = time(nullptr);
  g.t1 = g.t0 + forecast_hours * 3600;
  g.minL = 1000.0f;
  g.maxL = -1000.0f;

  for (const auto& p : d.predictions) {
    if (p.timestamp < g.t0 || p.timestamp > g.t1) continue;
    if (p.level < g.minL) g.minL = p.level;
    if (p.level > g.maxL) g.maxL = p.level;
  }
  // Make sure the true high/low fit in the scale (they can fall between 10-min samples)
  const HighLowTide hl[2] = { d.nextHigh, d.nextLow };
  for (const auto& h : hl) {
    if (h.timestamp < g.t0 || h.timestamp > g.t1) continue;   // also skips unset (0) entries
    if (h.level < g.minL) g.minL = h.level;
    if (h.level > g.maxL) g.maxL = h.level;
  }

  // Always include the 3 ft reference line in the visible range
  if (g.minL > 3.0f) g.minL = 3.0f;
  if (g.maxL < 3.0f) g.maxL = 3.0f;

  if (g.maxL - g.minL < 0.01f) g.maxL = g.minL + 1.0f;   // avoid divide-by-zero
  return g;
}

int graphX(const GraphScale& g, time_t t) {
  return GRAPH_X0 + (long)(t - g.t0) * (GRAPH_X1 - GRAPH_X0) / (long)(g.t1 - g.t0);
}

int graphY(const GraphScale& g, float level) {
  float norm = (level - g.minL) / (g.maxL - g.minL);
  return GRAPH_Y1 - (int)(norm * (GRAPH_Y1 - GRAPH_Y0));
}

//============================Run code==========================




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

// Find the next time the tide crosses `threshold`, in either direction.
// Returns 0 if no crossing is found within the fetched prediction window.
time_t findLevelCrossing(const TideData& d, float threshold) {
  time_t now = time(nullptr);

  for (size_t i = 0; i + 1 < d.predictions.size(); i++) {
    const TidePrediction& a = d.predictions[i];
    const TidePrediction& b = d.predictions[i + 1];

    if (b.timestamp < now) continue;   // this whole segment is already in the past

    bool aAbove = a.level >= threshold;
    bool bAbove = b.level >= threshold;

    if (aAbove != bAbove) {
      // Threshold falls between these two samples — interpolate the exact time
      float frac = (threshold - a.level) / (b.level - a.level);
      time_t crossTime = a.timestamp + (time_t)(frac * (b.timestamp - a.timestamp));
      if (crossTime >= now) return crossTime;   // only accept it if it's still ahead of us
    }
  }
  return 0;  // never crosses within the window we fetched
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
    TideData result = {{}, {0, 0}, {0, 0}, 0.0, false, 0, false};
    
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
                 "&product=predictions&interval=10&datum=MLLW&time_zone=lst_ldt&units=english&format=xml";
    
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

    result.next3ftCrossing = findLevelCrossing(result, THRESHOLD_LEVEL_FT);


    //=============Second API call for HiLo====================//
    String hilo_url = String(noaa_host) + "/api/prod/datagetter?station=" + station_id +
                      "&begin_date=" + begin_date + "&end_date=" + end_date +
                      "&product=predictions&interval=hilo&datum=MLLW&time_zone=lst_ldt&units=english&format=xml";
    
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

void updateCurrentLevel(TideData& d) {
  time_t now = time(nullptr);
  for (size_t i = 0; i + 1 < d.predictions.size(); i++) {
    const TidePrediction& a = d.predictions[i];
    const TidePrediction& b = d.predictions[i + 1];
    if (a.timestamp <= now && b.timestamp > now) {
      float frac = (float)(now - a.timestamp) / (b.timestamp - a.timestamp);
      d.currentLevel = a.level + frac * (b.level - a.level);   // linear interpolation
      d.isRising = b.level > a.level;
      break;
    }
  }
}

String formatTimeUntil(time_t target) {
  if (target == 0) return "--";              // tide was never populated
  long secs = (long)(target - time(nullptr));
  if (secs < 0) secs = 0;                    // already passed, don't show negatives
  int totalMins = secs / 60;
  char buf[16];
  snprintf(buf, sizeof(buf), "%dh %dm", totalMins / 60, totalMins % 60);
  return String(buf);
}


//=========================== Night shading ===========================//
const float SITE_LAT = 35.17f;     // Port San Luis
const float SITE_LON = -120.76f;

const int NIGHT_BAR_H     = 14;                 // pill height in px
const int NIGHT_BAR_Y     = GRAPH_Y1 + 10;      // top of pill (between curve area and x-axis line)
const int NIGHT_HATCH_GAP = 6;                  // px between diagonal lines (smaller = denser)

static double normDeg(double a) { a = fmod(a, 360.0); if (a < 0) a += 360.0; return a; }
static double normHr(double h)  { h = fmod(h, 24.0);  if (h < 0) h += 24.0;  return h; }

// Sunrise or sunset (as time_t) for the local day containing `ref`.
// Standard "sunrise equation" almanac algorithm, accurate to a minute or two.
time_t sunEvent(time_t ref, bool sunrise) {
  const double D2R = M_PI / 180.0, R2D = 180.0 / M_PI;
  struct tm ti;
  localtime_r(&ref, &ti);
  int N = ti.tm_yday + 1;

  double lngHour = SITE_LON / 15.0;
  double t = N + ((sunrise ? 6.0 : 18.0) - lngHour) / 24.0;
  double M = 0.9856 * t - 3.289;
  double L = normDeg(M + 1.916 * sin(M * D2R) + 0.020 * sin(2 * M * D2R) + 282.634);

  double RA = normDeg(R2D * atan(0.91764 * tan(L * D2R)));
  RA += floor(L / 90.0) * 90.0 - floor(RA / 90.0) * 90.0;
  RA /= 15.0;

  double sinDec = 0.39782 * sin(L * D2R);
  double cosDec = cos(asin(sinDec));
  double cosH = (cos(90.833 * D2R) - sinDec * sin(SITE_LAT * D2R)) / (cosDec * cos(SITE_LAT * D2R));
  if (cosH > 1.0 || cosH < -1.0) return 0;   // no sunrise/sunset (polar), not an issue here

  double H = R2D * acos(cosH);
  if (sunrise) H = 360.0 - H;
  H /= 15.0;

  double T  = H + RA - 0.06571 * t - 6.622;
  double UT = normHr(T - lngHour);           // UTC hour of the event

  // Anchor to this local day: build the UTC time, then pick the copy nearest local noon
  struct tm noon = ti;
  noon.tm_hour = 12; noon.tm_min = 0; noon.tm_sec = 0; noon.tm_isdst = -1;
  time_t noonT = mktime(&noon);

  time_t base = (noonT / 86400) * 86400 + (time_t)(UT * 3600.0);
  time_t best = base;
  for (int k = -1; k <= 1; k++) {
    time_t c = base + (time_t)k * 86400;
    if (labs((long)(c - noonT)) < labs((long)(best - noonT))) best = c;
  }
  return best;
}

// One hatched pill from time `a` to time `b` (clipped to the graph window)
void drawNightBar(const GraphScale& g, time_t a, time_t b) {
  if (a == 0 || b == 0) return;
  if (a < g.t0) a = g.t0;
  if (b > g.t1) b = g.t1;
  if (b <= a) return;

  int xa = graphX(g, a);
  int xb = graphX(g, b);
  int w  = xb - xa;
  if (w < 4) return;

  int h = NIGHT_BAR_H;
  int r = h / 2;
  if (w < h) r = w / 2;                       // very short bar: shrink the caps

  int yTop = NIGHT_BAR_Y;
  float yc = yTop + (h - 1) / 2.0f;           // vertical center

  // Diagonal hatch, clipped to the rounded ends column by column
  for (int x = xa; x <= xb; x++) {
    float dx = 0;
    if (x < xa + r)      dx = (xa + r) - x;
    else if (x > xb - r) dx = x - (xb - r);
    float inside = (float)r * r - dx * dx;
    if (inside < 0) continue;
    int half = (int)sqrtf(inside) - 1;        // -1 keeps hatch inside the outline
    for (int y = (int)(yc - half); y <= (int)(yc + half); y++) {
      if (((x + y) % NIGHT_HATCH_GAP) < 2) display.drawPixel(x, y, GxEPD_BLACK);   // 2px-thick "/" lines
    }
  }

  // Rounded outline on top
  display.drawRoundRect(xa, yTop, w + 1, h, r, GxEPD_BLACK);
}

// Draw every night that overlaps the graph window
void drawNightBars(const GraphScale& g) {
  for (int d = -1; d <= 1; d++) {
    struct tm ti;
    localtime_r(&g.t0, &ti);
    ti.tm_mday += d;
    ti.tm_hour = 12; ti.tm_min = 0; ti.tm_sec = 0; ti.tm_isdst = -1;
    time_t day = mktime(&ti);                 // noon on day d (mktime normalizes the date)

    time_t dusk = sunEvent(day, false);       // sunset on day d
    time_t dawn = sunEvent(day + 86400, true);// sunrise on day d+1
    drawNightBar(g, dusk, dawn);
  }
}



//=======================================================================================


void drawTideCurve(const TideData& d, const GraphScale& g) {
  bool havePrev = false;
  int px = 0, py = 0;

  for (const auto& p : d.predictions) {
    if (p.timestamp < g.t0 || p.timestamp > g.t1) continue;

    int x = graphX(g, p.timestamp);
    int y = graphY(g, p.level);

    if (havePrev) {
      display.drawLine(px, py,     x, y,     GxEPD_BLACK);
      display.drawLine(px, py + 1, x, y + 1, GxEPD_BLACK);  // fake 2px thickness
    }
    px = x;
    py = y;
    havePrev = true;
  }
}



//======================Drawing on E-ink display=================================//
const int LABEL_LINE_H = 18;   // pixel spacing between the two label lines (text size 2)
const int LABEL_GAP = 45;   // pixels between the dot and the label; increase to push farther away
const int AXIS_Y = GRAPH_Y1 + 30;      // y position of the x-axis line
const int TICK_LEN = 6;
const int TICK_STEP_HOURS = 4;

const int Y_TICK_LEN = 6;
const int Y_LABEL_GAP = 6;   // space between tick end and label text

void drawXAxis(const GraphScale& g) {
  display.setTextColor(GxEPD_BLACK);
  display.setTextSize(2);


  // Axis line (2 px thick, same trick as the curve)
  display.drawFastHLine(GRAPH_X0, AXIS_Y,     GRAPH_X1 - GRAPH_X0, GxEPD_BLACK);
  display.drawFastHLine(GRAPH_X0, AXIS_Y + 1, GRAPH_X1 - GRAPH_X0, GxEPD_BLACK);

  // First tick: the next whole hour after the window starts, bumped to an even hour
  time_t t = g.t0 - (g.t0 % 3600) + 3600;
  struct tm ti;
  localtime_r(&t, &ti);
  while (ti.tm_hour % TICK_STEP_HOURS != 0) {
    t += 3600;
    localtime_r(&t, &ti);
  }

  // One tick every 2 hours until the end of the window
  for (; t <= g.t1; t += TICK_STEP_HOURS * 3600) {
    int x = graphX(g, t);
    display.drawFastVLine(x, AXIS_Y + 2, TICK_LEN, GxEPD_BLACK);

    // Label like "8PM" or "12AM"
    localtime_r(&t, &ti);
    int h12 = ti.tm_hour % 12;
    if (h12 == 0) h12 = 12;
    String label = String(h12) + (ti.tm_hour >= 12 ? "PM" : "AM");
    drawCenteredText(label, x, AXIS_Y + TICK_LEN + 8);
  }
}

void drawYAxis(const GraphScale& g) {
  display.setTextColor(GxEPD_BLACK);
  display.setTextSize(2);

  // Axis line (2 px thick, same trick as elsewhere) — now on the right
  display.drawFastVLine(GRAPH_X1,     GRAPH_Y0, GRAPH_Y1 - GRAPH_Y0, GxEPD_BLACK);
  display.drawFastVLine(GRAPH_X1 + 1, GRAPH_Y0, GRAPH_Y1 - GRAPH_Y0, GxEPD_BLACK);

  int lo = (int)ceil(g.minL);
  int hi = (int)floor(g.maxL);

  for (int lvl = lo; lvl <= hi; lvl++) {
    int y = graphY(g, (float)lvl);
    display.drawFastHLine(GRAPH_X1 + 2, y, Y_TICK_LEN, GxEPD_BLACK);  // tick, into the right margin

    String label = String(lvl);   // no "ft" suffix
    drawVCenteredText(label, GRAPH_X1 + 2 + Y_TICK_LEN + Y_LABEL_GAP, y);
  }
}



// Print `s` horizontally centered on cx with its top edge at topY.
// Adafruit GFX has no "anchor='mm'", so we measure the text ourselves.
void drawCenteredText(const String& s, int cx, int topY) {
  int16_t bx, by;
  uint16_t bw, bh;
  display.getTextBounds(s, 0, 0, &bx, &by, &bw, &bh);

  int x = cx - bw / 2;
  x = constrain(x, GRAPH_X0, GRAPH_X1 - (int)bw);   // keep the label on screen
  display.setCursor(x - bx, topY - by);
  display.print(s);
}

// Print `s` with its left edge at leftX, vertically centered on cy
void drawVCenteredText(const String& s, int leftX, int cy) {
  int16_t bx, by;
  uint16_t bw, bh;
  display.getTextBounds(s, 0, 0, &bx, &by, &bw, &bh);
  display.setCursor(leftX - bx, cy - bh / 2 - by);
  display.print(s);
}

// Draw a dot on the curve plus a two-line label ("9:05 AM" / "5.2 ft") to its right
void drawTideMarker(const GraphScale& g, const HighLowTide& tide, bool isHigh) {
  if (tide.timestamp == 0) return;                              // never found
  if (tide.timestamp < g.t0 || tide.timestamp > g.t1) return;   // outside the graph window

  int x = graphX(g, tide.timestamp);
  int y = graphY(g, tide.level);

  display.fillCircle(x, y, 6, GxEPD_BLACK);

  display.setTextSize(2);

  String line1 = formatTime12h(tide.timestamp);
  String line2 = String(tide.level, 1) + " ft";

    int textX = x + LABEL_GAP;              // to the right of the dot
  int halfSpacing = LABEL_LINE_H / 2;

  // Keep the label's lower line above the night bar (text is ~14px tall at size 2)
  int maxLabelY = NIGHT_BAR_Y - 4 - 7 - halfSpacing;
  int labelY = min(y, maxLabelY);

  drawVCenteredText(line1, textX, labelY - halfSpacing);
  drawVCenteredText(line2, textX, labelY + halfSpacing);
}





void drawLeft(const TideData& tideData) {
  
  display.setTextColor(GxEPD_BLACK);

  // Current tide level
  display.setTextSize(3);
  
  display.setCursor(20, 125);
  display.print("Tide level now");
  
  display.setTextSize(5);
  display.setCursor(40, 170);
  display.print(tideData.currentLevel, 1);
  display.print(" ft ");
  display.write(tideData.isRising ? 24 : 25);

  //time until next high tide
  display.setTextSize(3);
  

  //time until next time tide reaches 3ft
  display.setFont();
  display.setTextSize(3);
  display.setCursor(20, 290);
  display.print("Time until 3ft:");
  display.setTextSize(5);
  display.setCursor(60, 340);
  display.print(tideData.next3ftCrossing == 0 ? String(forecast_hours) + "h +" : formatTimeUntil(tideData.next3ftCrossing));

}

void drawRight(const TideData& tideData) {
  if (tideData.predictions.empty()) return;
  GraphScale g = makeGraphScale(tideData);
  drawNightBars(g);
  drawXAxis(g);
  drawYAxis(g);

  // Dashed line at the 3ft threshold: walk left to right, alternating 6px drawn / 4px skipped
  int threshY = graphY(g, THRESHOLD_LEVEL_FT);
  for (int x = GRAPH_X0; x < GRAPH_X1; x += 10) display.drawFastHLine(x, threshY, 6, GxEPD_BLACK);
  
  drawTideCurve(tideData, g);
  drawTideMarker(g, tideData.nextHigh, true);
  drawTideMarker(g, tideData.nextLow,  false);
}


void drawRibbon() {
  display.setTextColor(GxEPD_BLACK);
  display.setFont();
  display.setTextSize(3);

  display.setCursor(340, 3);
  display.print(formatTime12h(time(nullptr)));
  display.drawFastHLine(0, RIBBON_H - 1, display.width(), GxEPD_BLACK);   // line under it
}


void partialRefreshLeft() {
  display.setPartialWindow(LEFT_X, LEFT_Y, LEFT_W, LEFT_H);
  display.firstPage();
  do {
    drawLeft(tideData);
  } while (display.nextPage());
}

void partialRefreshRibbon() {
  display.setPartialWindow(0, 0, display.width(), RIBBON_H);
  display.firstPage();
  do {
    drawRibbon();
  } while (display.nextPage());
}

void fullRefresh() {
  display.setFullWindow();
  display.firstPage();
  do {
    drawLeft(tideData);
    drawRight(tideData);
    drawRibbon();
  } while (display.nextPage());
}



void loop(void) {
  // Resync time every hour to account for clock drift
  if (millis() - lastNTPSync > NTP_SYNC_INTERVAL) {
    Serial.println("Resyncing NTP...");
    configTime(-8 * 3600, 1 * 3600, "pool.ntp.org", "time.nist.gov");
    lastNTPSync = millis();
  }
  


  if (passCount % FULL_REFRESH_EVERY == 0) {
    TideData fresh = fetchAndParseTideData();
    if (fresh.valid) tideData = fresh;
    updateCurrentLevel(tideData);
    fullRefresh();
  } else {
    updateCurrentLevel(tideData);
    partialRefreshLeft();
    partialRefreshRibbon();
  }
  passCount++;

  delay((60 - time(nullptr) % 60) * 1000);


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