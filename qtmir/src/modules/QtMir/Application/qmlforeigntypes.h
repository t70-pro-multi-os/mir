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

#ifndef QTMIR_QMLFOREIGNTYPES_H
#define QTMIR_QMLFOREIGNTYPES_H

#include <QQmlEngine>

#include <lomiri/shell/application/ApplicationInfoInterface.h>
#include <lomiri/shell/application/ApplicationManagerInterface.h>
#include <lomiri/shell/application/MirSurfaceInterface.h>

#include <mirsingleton.h>

#include "application_manager.h"
#include "surfacemanager.h"

namespace qtmir {

// Register the lomiri-shell-application QML types

struct ApplicationManagerInterfaceForeign
{
    Q_GADGET
    QML_FOREIGN(lomiri::shell::application::ApplicationManagerInterface)
    QML_NAMED_ELEMENT(ApplicationManagerInterface)
    QML_UNCREATABLE("Abstract interface. Cannot be created in QML")
};

struct ApplicationInfoInterfaceForeign
{
    Q_GADGET
    QML_FOREIGN(lomiri::shell::application::ApplicationInfoInterface)
    QML_NAMED_ELEMENT(ApplicationInfoInterface)
    QML_UNCREATABLE("Abstract interface. Cannot be created in QML")
};

struct MirSurfaceInterfaceForeign
{
    Q_GADGET
    QML_FOREIGN(lomiri::shell::application::MirSurfaceInterface)
    QML_NAMED_ELEMENT(MirSurface)
    QML_UNCREATABLE("MirSurface can't be instantiated from QML")
};

struct ApplicationManagerForeign
{
    Q_GADGET
    QML_FOREIGN(qtmir::ApplicationManager)
    QML_NAMED_ELEMENT(ApplicationManager)
    QML_SINGLETON

public:
    static ApplicationManager *create(QQmlEngine *, QJSEngine *) { return ApplicationManager::singleton(); }
};

struct SurfaceManagerForeign
{
    Q_GADGET
    QML_FOREIGN(qtmir::SurfaceManager)
    QML_NAMED_ELEMENT(SurfaceManager)
    QML_SINGLETON

public:
    static SurfaceManager *create(QQmlEngine *, QJSEngine *) { return SurfaceManager::instance(); }
};

struct MirForeign
{
    Q_GADGET
    QML_FOREIGN(qtmir::Mir)
    QML_NAMED_ELEMENT(Mir)
    QML_SINGLETON

public:
    static Mir *create(QQmlEngine *, QJSEngine *) { return Mir::instance(); }
};

} // namespace qtmir

#endif // QTMIR_QMLFOREIGNTYPES_H
