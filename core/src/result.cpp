#include "brain/result.h"

namespace brain {

QString toText(ResultCode code)
{
    switch (code) {
    case ResultCode::Ok: return QStringLiteral("ok");
    case ResultCode::NotFound: return QStringLiteral("not-found");
    case ResultCode::Conflict: return QStringLiteral("conflict");
    case ResultCode::Rejected: return QStringLiteral("rejected");
    case ResultCode::Busy: return QStringLiteral("busy");
    case ResultCode::Error: return QStringLiteral("error");
    }
    return QStringLiteral("error");
}

QString toText(RejectReason reason)
{
    switch (reason) {
    case RejectReason::None: return QStringLiteral("none");
    case RejectReason::Validation: return QStringLiteral("validation");
    case RejectReason::Secret: return QStringLiteral("secret");
    case RejectReason::Duplicate: return QStringLiteral("duplicate");
    case RejectReason::NotAllowed: return QStringLiteral("not-allowed");
    case RejectReason::InvalidState: return QStringLiteral("invalid-state");
    }
    return QStringLiteral("none");
}

} // namespace brain
