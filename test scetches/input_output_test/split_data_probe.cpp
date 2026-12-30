#include <Arduino.h>
#include "stm32h7xx_hal.h"

// Separate DATA nets. One-shot bench diagnostic only; not audio passthrough.
// Disconnect/mute the analogue amplifier before running the asymmetric pattern.
namespace {
constexpr uint16_t kWords = 64;  // 32 stereo frames, two 32-bit words/frame
static_assert(kWords % 2 == 0, "Stereo frames must be complete");

I2S_HandleTypeDef hi2s2 = {};
alignas(4) uint32_t txWords[kWords] = {};
alignas(4) uint32_t rxWords[kWords] = {};

void configurePins() {
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SPI2_CLK_ENABLE();

    // PB12 = WS, PB13 = CK, PB14 = SDI (WM8782 DOUT),
    // PB15 = SDO (CS4344 SDIN). The two DATA nets must not be joined.
    GPIO_InitTypeDef gpioB = {};
    gpioB.Pin = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
    gpioB.Mode = GPIO_MODE_AF_PP;
    gpioB.Pull = GPIO_NOPULL;
    gpioB.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    gpioB.Alternate = GPIO_AF5_SPI2;
    HAL_GPIO_Init(GPIOB, &gpioB);

    // PC6 = MCLK. Verify there is no competing active MCLK source.
    GPIO_InitTypeDef gpioC = gpioB;
    gpioC.Pin = GPIO_PIN_6;
    HAL_GPIO_Init(GPIOC, &gpioC);
}
} // namespace

void setup() {
    Serial.begin(115200);
    delay(1000);
    configurePins();

    const uint32_t clockHz = HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_SPI123);
    Serial.print("SPI123 clock: ");
    Serial.println(clockHz);
    if (!clockHz) {
        Serial.println("ERROR: No SPI123 kernel clock");
        return;
    }

    hi2s2.Instance = SPI2;
    hi2s2.Init.Mode = I2S_MODE_MASTER_FULLDUPLEX;
    hi2s2.Init.Standard = I2S_STANDARD_PHILIPS;
    hi2s2.Init.DataFormat = I2S_DATAFORMAT_24B;
    hi2s2.Init.MCLKOutput = I2S_MCLKOUTPUT_ENABLE;
    hi2s2.Init.AudioFreq = I2S_AUDIOFREQ_96K;
    hi2s2.Init.CPOL = I2S_CPOL_LOW;
    const HAL_StatusTypeDef initStatus = HAL_I2S_Init(&hi2s2);
    if (initStatus != HAL_OK) {
        Serial.print("I2S INIT ERROR: ");
        Serial.println(static_cast<int>(initStatus));
        Serial.println(HAL_I2S_GetError(&hi2s2), HEX);
        return;
    }

    // Distinct small values, useful to see both channel slots on the analyser.
    // No claim about sample alignment or playback until actual bench capture.
    for (uint16_t i = 0; i < kWords; i += 2) {
        txWords[i] = 0x00010000U;
        txWords[i + 1] = 0x00020000U;
    }

    // H7 full-duplex HAL uses one transfer count per 32-bit word in 24B mode
    // and advances each uint16_t pointer by two. Do not pass sizeof(txWords).
    const HAL_StatusTypeDef transferStatus = HAL_I2SEx_TransmitReceive(
        &hi2s2, reinterpret_cast<uint16_t*>(txWords),
        reinterpret_cast<uint16_t*>(rxWords), kWords, 100);
    const uint32_t errorMask = HAL_I2S_GetError(&hi2s2);
    const uint32_t statusRegister = SPI2->SR;
    // The blocking HAL normally keeps I2S running. End this one-shot probe
    // before USB serial printing, which otherwise produces underrun/overrun.
    __HAL_I2S_DISABLE(&hi2s2);

    Serial.print("TX/RX status: ");
    Serial.println(static_cast<int>(transferStatus));
    Serial.print("HAL error: 0x");
    Serial.println(errorMask, HEX);
    Serial.print("SPI2 status at end: 0x");
    Serial.println(statusRegister, HEX);
    if (transferStatus != HAL_OK || errorMask != HAL_I2S_ERROR_NONE) {
        Serial.println("PROBE ERROR: inspect the captured status and error mask");
        return;
    }
    Serial.print("RX words: ");
    Serial.print(rxWords[0], HEX);
    Serial.print(" ");
    Serial.println(rxWords[1], HEX);
    Serial.println("One block transferred; verify SDI and SDO on the bench.");
}

void loop() {
    delay(1000);  // No repeated transfers. Reset the MCU for another capture.
}
