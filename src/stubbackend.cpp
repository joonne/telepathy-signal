#include "stubbackend.h"

#include <QTimer>

void StubBackend::start()
{
    QTimer::singleShot(0, this, &Backend::connected);
}

void StubBackend::stop()
{
}
