#include "client/http_transport.hpp"

#include <algorithm>

namespace filenest {

bool IsAcceptedStatus(const int status, const std::span<const int> accepted_statuses) noexcept {
    return std::find(accepted_statuses.begin(), accepted_statuses.end(), status) != accepted_statuses.end();
}

} // namespace filenest
