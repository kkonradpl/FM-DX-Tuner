/*  SPDX-License-Identifier: GPL-3.0-or-later
 *
 *  FM-DX Tuner
 *  Copyright (C) 2023-2024  Konrad Kosmatka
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
#include <Wire.h>
#include "I2cWire.hpp"
#include "../Utils/Utils.hpp"
#include "../../Config.hpp"
#ifdef ARDUINO_ARCH_ESP32
#include <driver/gpio.h>
#endif

I2cWire::I2cWire(uint8_t _address) : address(_address >> 1)
{
}

void
I2cWire::init(void)
{
#if defined(ARDUINO_ARCH_STM32) && defined(TUNER_I2C_SDA) && defined(TUNER_I2C_SCL)
    Wire.setSDA(TUNER_I2C_SDA);
    Wire.setSCL(TUNER_I2C_SCL);
    Wire.begin();
#else
    Wire.begin();
#endif
    Wire.setClock(TUNER_I2C_CLOCK);
#ifdef ARDUINO_ARCH_ESP32
    /* Decrease I2C bus inteference */
    gpio_set_drive_capability((gpio_num_t)21, GPIO_DRIVE_CAP_0);
    gpio_set_drive_capability((gpio_num_t)22, GPIO_DRIVE_CAP_0);
#endif
}

bool
I2cWire::busStartWrite()
{
    this->transferOk = true;
    this->readInProgress = false;
    Wire.beginTransmission(this->address);
    return true;
}

bool
I2cWire::busStartRead(uint8_t length)
{
    this->transferOk = true;
    this->readInProgress = true;
    const size_t received = Wire.requestFrom(this->address, length, (uint8_t)true);
    if (received != length)
    {
        this->transferOk = false;
    }
    return received == length;
}

bool
I2cWire::busWrite(uint8_t data)
{
    const bool ok = (Wire.write(data) == 1);
    this->transferOk = this->transferOk && ok;
    return ok;
}

uint8_t
I2cWire::busRead()
{
    const int value = Wire.read();
    if (value < 0)
    {
        this->transferOk = false;
        return 0;
    }
    return (uint8_t)value;
}

bool
I2cWire::busRestartWrite(uint8_t address)
{
    if (Wire.endTransmission(false) != 0)
    {
        this->transferOk = false;
    }
    Wire.beginTransmission(address);
    this->readInProgress = false;
    return this->transferOk;
}

bool
I2cWire::busRestartRead(uint8_t address,
                        uint8_t length)
{
    if (Wire.endTransmission(false) != 0)
    {
        this->transferOk = false;
    }
    this->readInProgress = true;
    const size_t received = Wire.requestFrom(address, length, (uint8_t)true);
    if (received != length)
    {
        this->transferOk = false;
    }
    return this->transferOk;
}

void
I2cWire::clearStatus(void)
{
    this->transferOk = true;
    this->readInProgress = false;
}

bool
I2cWire::getStatus(void) const
{
    return this->transferOk;
}

void
I2cWire::busStop(void)
{
    /* Wire.requestFrom(..., true) already terminates the read with STOP.
       Calling endTransmission() after a read would start a spurious empty write. */
    if (this->readInProgress)
    {
        this->readInProgress = false;
        return;
    }

    if (Wire.endTransmission() != 0)
    {
        this->transferOk = false;
    }
}
