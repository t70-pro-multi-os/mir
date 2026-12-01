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

#ifndef FAKE_ORIENTATION_SENSOR_H
#define FAKE_ORIENTATION_SENSOR_H

#include <QPointer>
#include <QtSensors/QOrientationReading>
#include <QtSensors/QSensorManager>

class FakeOrientationBackend;

// Fake sensor for testing, registers itself on creation
class FakeOrientationSensor : public QSensorBackendFactory
{
public:
    FakeOrientationSensor();
    ~FakeOrientationSensor() override;

    void setOrientation(QOrientationReading::Orientation orientation);

    QSensorBackend *createBackend(QSensor *sensor) override;

private:
    QPointer<FakeOrientationBackend> m_backend;
};

#endif // FAKE_ORIENTATION_SENSOR_H
