#pragma once

// Only the non-installing identity-profile target supplies these definitions.
// In the ordinary DLL there are no timer calls, captures or profiling state.
#ifdef OSF_IDENTITY_PROFILE
#    include "Trace.h"
#    define IDENTITY_SCOPE(label, subject) IdentityPerf::Scope profileScope{ label, subject }
#    define IDENTITY_TIME(label, subject, expression) \
        IdentityPerf::Measure(label, subject, [&] { return expression; })
#else
#    define IDENTITY_SCOPE(label, subject) ((void)0)
#    define IDENTITY_TIME(label, subject, expression) (expression)
#endif
