// PresentMon 2.x's PresentData library logs through pmon::util::log, which
// requires the host module to supply a default channel. SpikeBuster does not
// collect PresentMon's internal diagnostics, so it supplies no channel, as
// PresentMon's own console application does.
#include <IntelPresentMon/CommonUtilities/log/Log.h>

namespace pmon::util::log {

std::shared_ptr<class IChannel> GetDefaultChannel() noexcept {
    return {};
}

} // namespace pmon::util::log
