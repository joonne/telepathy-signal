#pragma once

#include "backend.h"

// Stands in for the Presage back end until it exists: reports connected
// without contacting Signal.
class StubBackend : public Backend
{
    Q_OBJECT

public:
    using Backend::Backend;

    void start() override;
    void stop() override;
    void send(const OutgoingMessage &message) override;
};
