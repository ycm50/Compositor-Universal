#pragma once
//
// Photoshop's adjustment-layer blocks, read into our own Adjustment.
//
// A PSD stores an adjustment layer as a layer record with no pixels of its own plus one additional
// info block: 'levl' for Levels, 'curv' for Curves, 'hue2' for Hue/Saturation. This turns those
// blocks into the same Adjustment the adjustment layers use here, so an imported document edits
// and renders like one drawn in this app.

#include "Adjustment.h"

#include <QByteArray>

namespace comp {

/// Reads `payload` for the additional-info `key` ("levl", "curv", "hue2" or "hue "), or nothing
/// when the block is one this build does not read or is malformed.
std::optional<Adjustment> adjustmentFromPsdBlock(const QByteArray &key, const QByteArray &payload);

} // namespace comp
