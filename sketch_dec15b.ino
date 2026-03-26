#include <AiEsp32RotaryEncoder.h>
#include <AiEsp32RotaryEncoderNumberSelector.h>
#include <LedControl.h>
#include <arduinoFFT.h>
#include <Audio.h>
#include <psram_unique_ptr.hpp>
#include <EasyButton.h>
#include <LiquidCrystal_I2C.h>
#include <Arduino.h>
#include "driver/i2s.h"
#include "FS.h"
#include "SD.h"
#include "SPI.h"

#define PLAY_PAUSE_BUTTON_PIN 15

// sd card
#define SD_CS          5
#define SPI_MOSI      23
#define SPI_MISO      19
#define SPI_SCK       18

#define I2S_DOUT      27
#define I2S_BCLK      26
#define I2S_LRC       25

#define LED_DIN       14
#define LED_CLK       4
#define LED_CS        13

#define ROTARY_ENCODER_A_PIN 33
#define ROTARY_ENCODER_B_PIN 32
#define ROTARY_ENCODER_BUTTON_PIN 34
#define ROTARY_ENCODER_VCC_PIN -1 // We use 3.3V rail directly
#define ROTARY_ENCODER_STEPS 4

int16_t volume = 8;
int currentScreen = 0; // 0 for menu, 1 for song
char (*songList)[32]; // Our PSRAM array
uint32_t songPositions[1000];
int totalSongs = 0;
int currentIdx = 0;
volatile bool isMusicPlaying = false;
bool dataUpdated = false;
unsigned long lastActivityTime = 0;
bool lcdPower = true;
const unsigned long screenTimeout = 30000;

LedControl lc = LedControl(LED_DIN, LED_CLK, LED_CS, 1);
LiquidCrystal_I2C lcd(0x27, 16, 2); 
EasyButton playPauseButton(PLAY_PAUSE_BUTTON_PIN);
Audio audio(false);
AiEsp32RotaryEncoder rotaryEncoder = AiEsp32RotaryEncoder(
    ROTARY_ENCODER_A_PIN, 
    ROTARY_ENCODER_B_PIN, 
    ROTARY_ENCODER_BUTTON_PIN, 
    ROTARY_ENCODER_VCC_PIN, 
    ROTARY_ENCODER_STEPS
);

void setup() {
  delay(500);
  Serial.begin(115200);
  psramInit();
  if (!psramInit()) {
    Serial.println("PSRAM failed on first try. Retrying...");
    delay(1000);
    if(!psramInit()) ESP.restart(); 
  }
  playPauseButton.begin();
  playPauseButton.onPressed(toggleScreen);
  rotaryEncoder.begin();
  rotaryEncoder.setup([]{rotaryEncoder.readEncoder_ISR();});
  lcd.init();
  lcd.backlight();

  lc.shutdown(0, false);   
  lc.setScanLimit(0, 7);    
  lc.setIntensity(0, 0);      // Set brightness (0-15)
  lc.clearDisplay(0);
  lc.setLed(0, 0, 0, false);
  delay(50);
  // Serial.println("im in");
  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
  SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
  if(!SD.begin(SD_CS)) {
      Serial.println("Error: SD Card NOT found!");
      while(1);
  }
  // 3. Configure I2S Amplifier Pins
  delay(200);
  audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT);
  audio.setInBufferSize(600000);
  
  // 4. Set Volume (0 to 21)
  audio.setVolume(volume); 

  delay(200);
  songList = (char (*)[32]) ps_malloc(1000 * 32);
  // 5. Connect to the file in your music directory
  delay(200);
  loadSongs();
  Audio::audio_info_callback = my_audio_info;
}

void loadSongs() {
  File root = SD.open("/music");
  totalSongs = 0;

  while (1) {
    yield();
    
    uint32_t currentPos = root.position();
    File file = root.openNextFile();
    if (!file) break;
    String fileName = file.name();
    if (fileName.endsWith(".mp3")) {
      if (fileName.startsWith("/music/")) fileName = fileName.substring(7);
      strncpy(songList[totalSongs], fileName.c_str(), 31);
      songList[totalSongs][31] = '\0';
      songPositions[totalSongs] = currentPos;
      totalSongs++;
      file.close();
      if (totalSongs >= 1000) break;
    }
  }
  root.close();
}

void playByIndex() {
  int targetIdx = currentIdx;
  File root = SD.open("/music");
  if (!root) return;

  root.rewindDirectory(); // Ensure we start at the very beginning
  int count = 0;

  while (File file = root.openNextFile()) {
    if (!file.isDirectory()) {
      String n = file.name();
      // Match the same filtering you used in loadSongs
      if (n.endsWith(".mp3") || n.endsWith(".MP3")) {
        if (count == targetIdx) {
          audio.connecttoFS(SD, file.path());
          isMusicPlaying = true;
          Serial.printf("Playing Index %d: %s\n", targetIdx, file.path());
          file.close();
          root.close();
          return; 
        }
        count++;
        }
    }
    file.close();
  }
  root.close();
}

void toggleScreen() {
  lastActivityTime = millis();
  if (!lcdPower) {
    lcd.backlight();
    lcdPower = true;
    return;
  }

  if (currentScreen == 1) {
    currentScreen = 0;
    dataUpdated = true;
    updateDisplay();
    return;
  }

  if (currentScreen) {
    currentScreen = 1;
    dataUpdated = true;
    updateDisplay();
  } 
}

void playPauseMusic() {
  isMusicPlaying = !isMusicPlaying;
  audio.pauseResume();
  updateDisplay();
}

void updateDisplay() {
  if (dataUpdated) lcd.clear();
  lcd.setCursor(0,0);
  if (currentScreen == 0) {
    lcd.printf("> %s", songList[currentIdx]);
    if (currentIdx + 1 < totalSongs) {
      lcd.setCursor(0,1);
      lcd.printf("%s", songList[currentIdx+1]);
    }
  } else {
    lcd.printf("%s", songList[currentIdx]);
    lcd.setCursor(0,1);
    uint32_t current = audio.getAudioCurrentTime();
    uint32_t total = audio.getAudioFileDuration();

    // Calculate minutes and seconds
    int curMin = current / 60;
    int curSec = current % 60;
    int totMin = total / 60;
    int totSec = total % 60;
    char timeString[16];
    snprintf(timeString, sizeof(timeString), "%02d:%02d / %02d:%02d", 
              curMin, curSec, totMin, totSec);
    lcd.print(timeString);
  }
  dataUpdated = false;
}

void audio_process_i2s(int16_t* outBuff, int32_t validSamples, bool *continueI2S) {

  *continueI2S = true;
  if (!isMusicPlaying) return;

  int samplesPerCol = validSamples / 8;
  static int maxSeen = 2000;

  for (int col = 0; col < 8; col++) {
    int32_t sum = 0;
    for (int i = 0; i < samplesPerCol; i++) {
      sum += abs(outBuff[(col * samplesPerCol) + i]);
    }
    int avgVolume = sum / samplesPerCol;

    if (avgVolume > maxSeen) {
      maxSeen = avgVolume; 
    } else {
      maxSeen = maxSeen * 0.999; 
      if (maxSeen < 1000) maxSeen = 1000; 
    }

    int height = 0;
    if (avgVolume > 0) {
      float normalized = (float)avgVolume / maxSeen;
      height = pow(normalized, 0.5) * 8; // Square root helps pull up low values
    }
    
    height = constrain(height, 0, 8);

    // 3. Update LEDs
    for (int row = 0; row < 8; row++) {
      lc.setLed(0, col, row, row < height);
    }
  }
}

void audio_eof_mp3() {
  currentIdx++; 
  if(currentIdx >= totalSongs) currentIdx = 0;

  playByIndex();
  currentScreen = 1;
  dataUpdated = true;
  updateDisplay();
}

void my_audio_info(Audio::msg_t m) {
  switch(m.e){
    case Audio::evt_eof:
      audio_eof_mp3();
      break;
  }
}

void readEncoder() {
  int16_t delta = rotaryEncoder.encoderChanged();

  if (delta != 0) {
    lastActivityTime = millis();
    if (!lcdPower) {
      lcd.backlight();
      lcdPower = true;
      return;
    }
    if (currentScreen == 0) {
      if (delta < 0) {
        currentIdx = min(currentIdx + 1, totalSongs - 1);
      } else {
        currentIdx = max(0, currentIdx - 1);
      }
      dataUpdated = true;
    } else {
      if (delta < 0) {
        volume = max(0, volume-1);
      } else {
        volume = min(21,volume+1);
      }
      audio.setVolume(volume);
    }
  }


  if (rotaryEncoder.isEncoderButtonClicked()) {
    lastActivityTime = millis();
    if (!lcdPower) {
      lcd.backlight();
      lcdPower = true;
      return;
    }
    if (currentScreen == 0) {
      playByIndex();
      currentScreen = 1;
      lcd.clear();
      updateDisplay();
    } else {
      playPauseMusic();
    }
  }
}

unsigned long lastms = 0;
unsigned long currentms = 0;
void loop() {
  currentms = millis();

  playPauseButton.read();

  audio.loop();
  readEncoder();

  if (lcdPower && (millis() - lastActivityTime > screenTimeout)) {
    lcd.noBacklight();
    lcdPower = false;
    Serial.println("LCD going to sleep...");
  }

  if ((currentms - lastms) >= 300) {
    lastms = currentms;
    updateDisplay();
  }
}