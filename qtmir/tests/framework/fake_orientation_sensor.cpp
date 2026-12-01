/*
 * Copyright (C) 2026 UBports Foundation
 *
 * This program is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3, as published by
 * the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranties of MERCHANTABILITY,
 * SATISFACTORY QUALITY, or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "fake_orientation_sensor.h"

#include <QtSensors/QOrientationSensor>
#include <QtSensors/QSensorBackend>
#include <QDebug>

namespace {
const char *const fakeBackendId = "qtmir.test.orientation";
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
const char *const sensorType = QOrientationSensor::sensorType;
#else
const char *const sensorType = QOrientationSensor::type;
#endif
}

class FakeOrientationBackend : public QSensorBackend
{
public:
    explicit FakeOrientationBackend(QSensor *sensor) : QSensorBackend(sensor)
    {
        m_reading = setReading<QOrientationReading>(nullptr);
    }

    void start() override { m_active = true; }
    void stop() override { m_active = false; }

    void deliver(QOrientationReading::Orientation orientation)
    {
        if (!m_active) {
            qWarning() << "Fake orientation sensor is not active, ignoring value!";
            return;
        }
        m_reading->setOrientation(orientation);
        newReadingAvailable();
    }

private:
    QOrientationReading *m_reading;
    bool m_active = false;
};

FakeOrientationSensor::FakeOrientationSensor()
{
    QSensorManager::registerBackend(sensorType, fakeBackendId, this);
    QSensorManager::setDefaultBackend(sensorType, fakeBackendId);
}

FakeOrientationSensor::~FakeOrientationSensor()
{
    QSensorManager::unregisterBackend(sensorType, fakeBackendId);
}

QSensorBackend *FakeOrientationSensor::createBackend(QSensor *sensor)
{
    Q_ASSERT(!m_backend);
    m_backend = new FakeOrientationBackend(sensor);
    return m_backend;
}

void FakeOrientationSensor::setOrientation(QOrientationReading::Orientation orientation)
{
    Q_ASSERT(m_backend);
    m_backend->deliver(orientation);
}
