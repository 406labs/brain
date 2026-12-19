#pragma once

#include "brain/result.h"

// Returns the outcome from the enclosing function unless it is a success.
#define BRAIN_TRY(expression)                                                                                 \
    do {                                                                                                      \
        const ::brain::Outcome brainTryOutcome = (expression);                                                \
        if (!brainTryOutcome)                                                                                 \
            return brainTryOutcome;                                                                           \
    } while (false)
