#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include "core/Connection.h"

// ---------------------------------------------------------------------------
// BaseMethod — abstract base for every connection protocol
//
// Each concrete method provides:
//   buildArgv()     — full argv to exec (program + args), no shell expansion
//   optionsWidget() — a QWidget shown in the "Method" tab of ConnectionEdit
//   readFromWidget()/ writeToWidget() — sync between widget and Connection
// ---------------------------------------------------------------------------

class BaseMethod
{
public:
    virtual ~BaseMethod() = default;

    // Human-readable name shown in the method combo box
    virtual QString name() const = 0;

    // Identifier stored in Connection::method
    virtual QString id() const = 0;

    // Default port for this protocol
    virtual int defaultPort() const = 0;

    // Build the command + arguments to execute.
    // The returned list is passed directly to QProcess::start() /
    // QTermWidget::setProgram() + setArgs() — no shell interpolation.
    virtual QStringList buildArgv(const Connection &conn) const = 0;

    // Return a widget showing protocol-specific options.
    // Ownership transfers to the caller.
    virtual QWidget *optionsWidget(QWidget *parent = nullptr) const = 0;

    // Populate the options widget from a connection.
    virtual void writeToWidget(const Connection &conn, QWidget *widget) const = 0;

    // Read values from the options widget back into a connection.
    virtual void readFromWidget(QWidget *widget, Connection &conn) const = 0;
};
