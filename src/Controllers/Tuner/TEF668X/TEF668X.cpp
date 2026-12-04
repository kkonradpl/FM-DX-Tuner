/*  SPDX-License-Identifier: GPL-3.0-or-later
 *
 *  FM-DX Tuner
 *  Copyright (C) 2023-2025  Konrad Kosmatka
 *
 *  This program is free software; you can redistribute it and/or
 *  modify it under the terms of the GNU General Public License
 *  as published by the Free Software Foundation; either version 3
 *  of the License, or (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 */

#include <Arduino.h>
#if defined(ARDUINO_ARCH_AVR) || defined(ARDUINO_ARCH_STM32)
#include <avr/pgmspace.h>
#else
#include <pgmspace.h>
#endif

#include "../../../Comm.hpp"
#include "TEF668X.hpp"
#include "Lithio.hpp"
#include "Lithio_V101_p119.hpp"
#include "Lithio_V102_p224.hpp"
#include "Lithio_V205_p512.hpp"
#include "../Common/Bandwidth.hpp"
#include "../../../Utils/Utils.hpp"
#include "../../../../ConfigTEF668X.hpp"

void
TEF668X::setup()
{
#if TUNER_TEF668X_RDS_DAVN
    pinMode(TUNER_TEF668X_PIN_RDS_DAVN, INPUT);
#endif
#if TUNER_TEF668X_DAC_CONF
    pinMode(TUNER_TEF668X_PIN_DAC_CONF, INPUT_PULLUP);
#endif
    i2c.init();
}

bool
TEF668X::start()
{
    delay(5);

    State state;
    if (!this->readState(state))
    {
        return false;
    }

    if (state == STATE_BOOT)
    {
        if (!i2c.writeConfig(LITHIO_START))
        {
            return false;
        }
        delay(50);
    }

    if (!this->readVersion())
    {
        return false;
    }

#if TUNER_TEF668X_REF_CLOCK == 55466670
    /* The Headless board's 55.46667 MHz reference is supported only by V205. */
    if (this->version != 205)
    {
        return false;
    }
#endif

    if (!i2c.writeConfig(LITHIO_RESET))
    {
        return false;
    }
    delay(5);

    if (!this->patch())
    {
        return false;
    }

    if (!i2c.writeConfig(LITHIO_START))
    {
        return false;
    }
    delay(50);

    if (!this->readState(state))
    {
        return false;
    }

    if (state == STATE_IDLE)
    {
#if TUNER_TEF668X_REF_CLOCK == 0
        const bool clockSelect = digitalRead(TUNER_TEF668X_PIN_REF_CLOCK);
        const uint32_t refClock = clockSelect ? 4000000 : 9216000;
#else
        const uint32_t refClock = TUNER_TEF668X_REF_CLOCK;
#endif
        if (!i2c.write(MODULE_APPL, APPL_Set_ReferenceClock, 3,
                       (uint16_t)(refClock >> 16),
                       (uint16_t)refClock,
                       (uint16_t)0x0000))
        {
            return false;
        }

        if (!i2c.write(MODULE_APPL, APPL_Activate, 1, 0x0001))
        {
            return false;
        }
        delay(100);
    }

    if (!this->readState(state))
    {
        return false;
    }

    if (state != STATE_ACTIVE &&
        state != STATE_ACTIVE_FM &&
        state != STATE_ACTIVE_AM)
    {
        return false;
    }

    if (!i2c.writeConfig(LITHIO_CONFIG) ||
        !i2c.writeConfig(this->fmsi ? LITHIO_CONFIG_FMSI : LITHIO_CONFIG_STEREO))
    {
        return false;
    }

    if (!i2c.write(MODULE_APPL, APPL_Set_OperationMode, 1, 0))
    {
        return false;
    }
    delay(32);

    /* The delay of 16 ms seems to be sufficient for 6687/V205, but
       longer delay can improve compatibility with untested versions. */

#if TUNER_TEF668X_DAC_CONF
    if (!digitalRead(TUNER_TEF668X_PIN_DAC_CONF))
    {
        /* Output MPX by default when the pin is low */
        if (!i2c.write(MODULE_FM, FM_Set_Specials, 1, 1))
        {
            return false;
        }
    }
#endif

    timerQuality.set(this->qualityInterval);
#if TUNER_TEF668X_RDS_DAVN == false
    timerRds.set(this->rdsInterval);
#endif
    timerUnmute.set(0);

    return true;
}

void
TEF668X::shutdown()
{
    i2c.write(MODULE_APPL, APPL_Set_OperationMode, 1, 1);
    this->timerQuality.unset();
#if TUNER_TEF668X_RDS_DAVN == false
     this->timerRds.unset();
#endif
    this->timerMute.unset();
    this->timerUnmute.unset();
}

void
TEF668X::hello()
{
}

void
TEF668X::loop()
{
    if (this->timerQuality.process(Timer::Continous))
    {
        this->readQuality();
    }

    if (mode == MODE_FM)
    {
#if TUNER_TEF668X_RDS_DAVN
        if (!digitalRead(TUNER_TEF668X_PIN_RDS_DAVN))
#else
        if (this->timerRds.process(Timer::Continous))
#endif
        {
            this->readRds();
        }
    }

    if (this->timerMute.process(Timer::Oneshot))
    {
        i2c.write(MODULE_AUDIO, AUDIO_Set_Mute, 1, 1);
    }

    if (this->timerUnmute.process(Timer::Oneshot))
    {
        i2c.write(MODULE_AUDIO, AUDIO_Set_Mute, 1, 0);
    }
}

void
TEF668X::resetQuality()
{
    this->rssi.reset();
    this->cci.reset();
    this->bw.reset();
}

void
TEF668X::resetRds()
{
    const uint16_t mode = (this->fmsi ? 3 : 1);
    constexpr uint16_t restart = 1;
    constexpr uint16_t interface = (TUNER_TEF668X_RDS_DAVN ? 2 : 0);
    i2c.write(MODULE_FM, FM_Set_RDS, 3, mode, restart, interface);
}

bool
TEF668X::setMode(Mode value)
{
    constexpr uint16_t modePreset = 1;
    const uint32_t previousFrequency = this->frequency;
    const uint32_t previousStep = this->step;
    uint32_t targetFrequency = this->frequency;
    bool ok = false;

    switch (value)
    {
        case MODE_FM:
            targetFrequency = constrain(targetFrequency, this->minVhfFreq, this->maxVhfFreq);
            ok = i2c.write(MODULE_FM, FM_Tune_To, 2, modePreset, targetFrequency / 10);
            if (ok)
            {
                this->step = 10;
            }
            break;

        case MODE_AM:
            targetFrequency = constrain(targetFrequency, this->minHfFreq, this->maxHfFreq);
            ok = i2c.write(MODULE_AM, AM_Tune_To, 2, modePreset, targetFrequency);
            if (ok)
            {
                this->step = 1;
            }
            break;

        default:
            return false;
    }

    if (!ok)
    {
        this->frequency = previousFrequency;
        this->step = previousStep;
        return false;
    }

    this->frequency = targetFrequency;
    this->mode = value;
    this->qualityDelay = 32;
    return true;
}

bool
TEF668X::setFrequencyFM(uint32_t value,
                        TuneFlags flags)
{
    const uint32_t previousFrequency = this->frequency;
    const uint32_t targetFrequency = value / 10 * 10;
    this->frequency = targetFrequency;

    if (this->mode != MODE_FM)
    {
        /* The frequency is applied together with the mode change. */
        if (!this->setMode(MODE_FM))
        {
            this->frequency = previousFrequency;
            return false;
        }
        return true;
    }

    /* Use Jump instead of Preset mode for shorter mute. */
    constexpr uint16_t modeJump = 4;
    if (!i2c.write(MODULE_FM, FM_Tune_To, 2, modeJump, targetFrequency / 10))
    {
        this->frequency = previousFrequency;
        return false;
    }

    if ((flags & TUNE_SCAN) == 0)
    {
        constexpr Timer::Interval muteDelay = 3;
        this->timerMute.set(muteDelay);
        constexpr Timer::Interval unmuteDelay = 7;
        this->timerUnmute.set(unmuteDelay);
    }

    this->qualityDelay = 2;
    return true;
}

bool
TEF668X::setFrequencyAM(uint32_t value,
                        TuneFlags flags)
{
    (void)flags;
    const uint32_t previousFrequency = this->frequency;
    this->frequency = value;

    if (this->mode != MODE_AM)
    {
        /* The frequency is applied together with the mode change. */
        if (!this->setMode(MODE_AM))
        {
            this->frequency = previousFrequency;
            return false;
        }
        return true;
    }

    constexpr uint16_t modePreset = 1;
    if (!i2c.write(MODULE_AM, AM_Tune_To, 2, modePreset, this->frequency))
    {
        this->frequency = previousFrequency;
        return false;
    }

    this->qualityDelay = 2;
    return true;
}

bool
TEF668X::setFrequency(uint32_t value,
                      TuneFlags flags)
{
    bool tuned = false;
    if (value >= this->minVhfFreq && value <= this->maxVhfFreq)
    {
        tuned = this->setFrequencyFM(value, flags);
    }
    else if (value >= this->minHfFreq && value <= this->maxHfFreq)
    {
        tuned = this->setFrequencyAM(value, flags);
    }
    else
    {
        return false;
    }

    if (!tuned)
    {
        return false;
    }

    if (this->alignment != 0 && !this->setAlignment(0))
    {
        return false;
    }

    return true;
}

bool
TEF668X::setBandwidth(uint32_t value)
{
    if (this->mode != MODE_FM && this->mode != MODE_AM)
    {
        return false;
    }

    const uint16_t *table = (this->mode == MODE_FM) ? LITHIO_BANDWIDTH_FM : LITHIO_BANDWIDTH_AM;
    const uint16_t bandwidth = Bandwidth::lookup(table, value / 1000, NULL);
    const uint16_t mode = (this->mode == MODE_FM && value == 0) ? 1 : 0;

    bool ok = false;
    if (this->mode == MODE_AM)
    {
        ok = i2c.write(MODULE_AM, AM_Set_Bandwidth, 2,
                       mode,
                       bandwidth * 10);
    }
    else
    {
        const uint16_t controlSensitivity = 100;
        const uint16_t lowLevelSensitivity = 100;
        const uint16_t minBandwidth = 56;
        const uint16_t nominalBandwidth = 236;
        const uint16_t controlAttack = 300;

        ok = i2c.write(MODULE_FM, FM_Set_Bandwidth, 7,
                       mode,
                       bandwidth * 10,
                       controlSensitivity * 10,
                       lowLevelSensitivity * 10,
                       minBandwidth * 10,
                       nominalBandwidth * 10,
                       controlAttack);
    }

    if (ok)
    {
        this->bandwidth = (mode == 0 ? (uint32_t)bandwidth * 1000 : 0);
    }
    return ok;
}

bool
TEF668X::setDeemphasis(uint32_t value)
{
    switch (value)
    {
        //case 50:
        case 0:
            return i2c.write(MODULE_FM, FM_Set_Deemphasis, 1, 500);

        //case 75:
        case 1:
            return i2c.write(MODULE_FM, FM_Set_Deemphasis, 1, 750);

        //case 0:
        case 2:
            return i2c.write(MODULE_FM, FM_Set_Deemphasis, 1, 0);
    }

    return false;
}

bool
TEF668X::setAgc(uint32_t value)
{
    if (this->mode == MODE_FM)
    {
        constexpr uint16_t minAgc = 840;
        constexpr uint16_t maxAgc = 920;
        
        const uint16_t agc = map(value, 0, 3, maxAgc, minAgc);
        return i2c.write(MODULE_FM, FM_Set_RFAGC, 2, agc, 0);
    }

    if (this->mode == MODE_AM)
    {
        constexpr uint16_t minAgc = 940;
        constexpr uint16_t maxAgc = 1020;

        const uint16_t agc = map(value, 0, 3, maxAgc, minAgc);
        return i2c.write(MODULE_AM, AM_Set_RFAGC, 1, agc);
    }

    return false;
}

bool
TEF668X::setAlignment(uint32_t value)
{
    /* 6 dB steps, max attenuation is 36 dB */
    value = ((value + 3) / 6) * 6;
    const uint32_t limit = 36;
    const uint32_t target = min(value, limit);

    if (this->mode == MODE_FM)
    {
        if (!i2c.write(MODULE_FM, FM_Set_Antenna, 2, (uint16_t)target * 10, 420))
        {
            return false;
        }
        this->alignment = target;
        return true;
    }
    else if (this->mode == MODE_AM)
    {
        if (!i2c.write(MODULE_AM, AM_Set_Antenna, 1, (uint16_t)target * 10))
        {
            return false;
        }
        this->alignment = target;
        return true;
    }

    return false;
}

bool
TEF668X::setVolume(uint8_t value)
{
    int16_t volume = map(value, 0, 100, -600, 0);

    if (value != 0)
    {
        constexpr int16_t gain =
            static_cast<int16_t>(TUNER_TEF668X_VOLUME_GAIN * 10.0f +
                                (TUNER_TEF668X_VOLUME_GAIN >= 0 ? 0.5f : -0.5f));
        volume += gain;
    }

    return i2c.write(MODULE_AUDIO, AUDIO_Set_Volume, 1, volume);
}

bool
TEF668X::setOutputMode(OutputMode value)
{
    switch (value)
    {
        case OUTPUT_MODE_STEREO:
#if TUNER_TEF668X_DAC_CONF == false
            if (!i2c.write(MODULE_FM, FM_Set_Specials, 1, 0))
            {
                return false;
            }
#endif
            return i2c.write(MODULE_FM, FM_Set_Stereo_Min, 2, 0, 400);

        case OUTPUT_MODE_MONO:
#if TUNER_TEF668X_DAC_CONF == false
            if (!i2c.write(MODULE_FM, FM_Set_Specials, 1, 0))
            {
                return false;
            }
#endif
            return i2c.write(MODULE_FM, FM_Set_Stereo_Min, 2, 2, 400);

        case OUTPUT_MODE_MPX:
            return i2c.write(MODULE_FM, FM_Set_Specials, 1, 1);

        default:
            return false;
    }
}

bool
TEF668X::setCustom(const char *name,
                   const char *value)
{
    (void)name;
    if (!i2c.write(MODULE_FM, FM_Set_ChannelEqualizer, 1, (value[0] == '1')))
    {
        return false;
    }
    /* TODO */
    return i2c.write(MODULE_FM, FM_Set_MphSuppression, 1, (value[1] == '1'));
}

bool
TEF668X::getQuality()
{
    if (!this->rssi.isAvailable())
    {
        /* Force update */
        this->readQuality();

        if (this->rssi.isAvailable())
        {
            /* Reset timer if force update succedeed */
            this->timerQuality.set(this->qualityInterval);
            return true;
        }

        return false;
    }

    return true;
}

int16_t
TEF668X::getQualityRssi(QualityMode mode)
{
    if (!this->rssi.isAvailable())
    {
        return 0;
    }

    const bool fast = (mode == TunerDriver::QUALITY_FAST);
    const int16_t value = fast ? this->rssi.getLast() : this->rssi.getAvg();

    /* [dBf] = [dBµV] - 10 * log10(75) + 30
       [dBf] = [dBµV] + 11.25
       TODO: Use dBµV as main unit */
    constexpr int16_t dbfOffset = 1125;

    return value + dbfOffset;
}

int16_t
TEF668X::getQualityCci(QualityMode mode)
{
    if (!this->cci.isAvailable())
    {
        return -1;
    }

    constexpr int16_t wamMin = 32;
    constexpr int16_t wamMax = 360;
    constexpr int16_t cciMin = 0;
    constexpr int16_t cciMax = 100;

    const bool fast = (mode == TunerDriver::QUALITY_FAST);
    const int16_t value = fast ? this->cci.getLast() : this->cci.getAvg();
    return map(constrain(value, wamMin, wamMax), wamMin, wamMax, cciMin, cciMax);
}

int16_t
TEF668X::getQualityAci(QualityMode mode)
{
    if (this->mode != MODE_FM ||
        !this->bw.isAvailable() ||
        this->bandwidth != 0)
    {
        return -1;
    }

    constexpr int16_t bwMin = 56;
    constexpr int16_t bwMax = 236;
    constexpr int16_t aciMin = 0;
    constexpr int16_t aciMax = 100;

    return map(constrain(this->bw.getAvg(), bwMin, bwMax), bwMax, bwMin, aciMin, aciMax);
}

int16_t
TEF668X::getQualityModulation(QualityMode mode)
{
    (void)mode;
    /* TODO */
    return -1;
}

int16_t
TEF668X::getQualityOffset(QualityMode mode)
{
    (void)mode;
    /* TODO */
    return -1;
}

int16_t
TEF668X::getQualityBandwidth(QualityMode mode)
{
    (void)mode;
    /* TODO */
    return -1;
}

bool
TEF668X::getQualityStereo(QualityMode mode)
{
    (void)mode;
    if (this->mode == MODE_FM)
    {
        return this->readStereo();
    }

    return false;
}

const char*
TEF668X::getName()
{
    return this->tuner;
}

bool
TEF668X::readState(State &state)
{
    uint16_t rawState = 0;
    if (!i2c.read(MODULE_APPL, APPL_Get_Operation_Status, 1, &rawState))
    {
        return false;
    }

    if (rawState > STATE_ACTIVE_AM)
    {
        return false;
    }

    state = (State)rawState;
    return true;
}

bool
TEF668X::readVersion()
{
    IdData data{};
    if (!i2c.read(MODULE_APPL, APPL_Get_Identification,
                  sizeof(IdData) / sizeof(uint16_t),
                  (uint16_t*)&data))
    {
        return false;
    }

    const uint8_t type = (data.device >> 8);
    const uint8_t variant = (uint8_t)data.device;
    const uint8_t versionHwMajor = (uint8_t)(data.versionHw >> 8);
    const uint8_t versionSwMajor = (uint8_t)(data.versionSw >> 8);

    this->version = 0;
    this->fmsi = false;

    char id = 'X';
    if (type == 9)
    {
        switch (variant)
        {
            case 14: /* TEF6686A Lithio */
                id = '6';
                break;

            case 1: /* TEF6687A Lithio FMSI */
                id = '7';
                this->fmsi = true;
                break;

            case 9: /* TEF6688A Lithio DR */
                id = '8';
                break;

            case 3: /* TEF6689A Lithio FMSI DR */
                id = '9';
                this->fmsi = true;
                break;
        }
        
        this->version = 100 * versionHwMajor + versionSwMajor;
        snprintf(this->tuner, sizeof(this->tuner),
                 "TEF668%c/V%d", id, this->version);
    }
    else if (type == 7)
    {
        switch (variant)
        {
            case 7: /* TEA6850 Tiger-2 */
                id = '0';
                break;

            case 5: /* TEA6851 Tiger-2 Premium */
                id = '1';
                break;

            case 4: /* TEA6852 Tiger-2 Premium RDS */
                id = '2';
                break;

            case 6: /* TEA6853 Tiger-2 Digital */
                id = '3';
                break;
        }

        snprintf(this->tuner, sizeof(this->tuner),
                 "TEA685%c", id);
    }
    else
    {
        snprintf(this->tuner, sizeof(this->tuner),
                 "%d,%d/%d,%d", type, variant, versionHwMajor, versionSwMajor);
    }
    return true;
}

void
TEF668X::readQuality()
{
    QualityData data{};
    const uint8_t module = (this->mode == MODE_FM) ? MODULE_FM : MODULE_AM;
    const uint8_t command = (this->mode == MODE_FM) ?
                            (uint8_t)FM_Get_Quality_Status :
                            (uint8_t)AM_Get_Quality_Status;
    if (!i2c.read(module, command,
                  sizeof(QualityData) / sizeof(uint16_t),
                  (uint16_t*)&data))
    {
        return;
    }

    if (data.status == 0xFFFA || data.status == 0xFFFF)
    {
        /* Invalid state or an all-ones response (typically a bus fault). */
        return;
    }

    const uint16_t timestamp = data.status & 0x1FF;
    const uint16_t delay = (uint16_t)this->qualityDelay * 10;
    if (timestamp >= delay &&
        data.level >= -200 &&
        data.level <= 1200)
    {
        this->rssi.add(data.level * 10);
        this->cci.add(data.coChannel);
        this->bw.add(data.bandwidth / 10);
    }
}

void
TEF668X::readRds()
{
    RdsData data{};
    if (!i2c.read(MODULE_FM, FM_Get_RDS_Data,
                  sizeof(RdsData) / sizeof(uint16_t),
                  (uint16_t*)&data))
    {
        return;
    }

    if (data.status == 0xFFFF)
    {
        return;
    }

    const uint8_t status = (uint8_t)(data.status >> 8);
    if ((status & B10000000) == 0)
    {
        /* Data available flag == 0 */
        return;
    }

    if ((status & B00100000))
    {
        /* Ignore first PI data, will be repeated in continuous operation */
        /* TODO: Update RDS indicator */
        return;
    }

    const uint8_t errors = (uint8_t)(data.errors >> 8);
    this->piBuffer.add(data.blockA, errors & B11000000);
    this->rdsBuffer.set(RdsGroupBuffer::BLOCK_A, data.blockA, (errors & B11000000) >> 6);
    this->rdsBuffer.set(RdsGroupBuffer::BLOCK_B, data.blockB, (errors & B110000) >> 4);
    this->rdsBuffer.set(RdsGroupBuffer::BLOCK_C, data.blockC, (errors & B1100) >> 2);
    this->rdsBuffer.set(RdsGroupBuffer::BLOCK_D, data.blockD, (errors & B11));
}

bool
TEF668X::readStereo()
{
    uint16_t data = 0;
    if (!i2c.read(MODULE_FM, FM_Get_Signal_Status, 1, &data) ||
        data == 0xFFFF)
    {
        return false;
    }
    return (data >> 8) & B10000000;
}

bool
TEF668X::patch()
{
#if TUNER_TEF668X_PATCH_V101
    if (this->version == 101)
    {
        return i2c.writeConfig(LITHIO_PATCH) &&
               i2c.writePatch(LITHIO_PATCH_V101, LITHIO_PATCH_V101_LEN) &&
               i2c.writeConfig(LITHIO_LUT) &&
               i2c.writePatch(LITHIO_LUT_V101, LITHIO_LUT_V101_LEN);
    }
#endif
    
#if TUNER_TEF668X_PATCH_V102
    if (this->version == 102)
    {
        return i2c.writeConfig(LITHIO_PATCH) &&
               i2c.writePatch(LITHIO_PATCH_V102, LITHIO_PATCH_V102_LEN) &&
               i2c.writeConfig(LITHIO_LUT) &&
               i2c.writePatch(LITHIO_LUT_V102, LITHIO_LUT_V102_LEN);
    }
#endif

#if TUNER_TEF668X_PATCH_V205
    if (this->version == 205)
    {
        if (!i2c.writeConfig(LITHIO_PATCH) ||
            !i2c.writePatch(LITHIO_PATCH_V205, LITHIO_PATCH_V205_LEN) ||
            !i2c.writeConfig(LITHIO_LUT) ||
            !i2c.writePatch(LITHIO_LUT_V205, LITHIO_LUT_V205_LEN))
        {
            return false;
        }

        this->minVhfFreq = 64000;
        return true;
    }
#endif
    return true;
}
