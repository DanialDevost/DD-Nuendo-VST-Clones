# Channel Strip — prototype v0.1

A separate VST3 (ChSt) containing the existing EQ and PRE plus Gate, Standard Compressor, split-band De-Esser, asymmetric tube-style saturation, and true-peak lookahead limiter. The existing Channel EQ plugin (ChEq) is unchanged. All five new modules default off; the EQ defaults flat and PRE defaults unity.

## Signal path
PRE is fixed first. The six other modules can be dragged by their headers or moved with left/right arrows. Their order is saved with the plug-in state. Reordering changes processing order at the next audio block; stop playback when changing it to avoid discontinuities. Controls are independently host-automatable; order itself is not automatable.

## Limiter
The limiter uses four-phase normalized 16-tap windowed-sinc interpolation and a conservative signed-lobe bound to constrain reconstructed peaks in that model. A 0.1 dB safety margin is included. Lookahead is 5 ms (rounded up in samples), and the strip reports that fixed latency even with LIMIT off; bypass is a delay-only path. Enabling the limiter during playback may briefly mute queued audio to preserve the modeled ceiling. Ceiling applies at the limiter output only; place LIMIT last for final output protection. Independent ITU/EBU measurement and host testing are still required. This prototype is not a certified true-peak limiter. Saturation is not oversampled yet. The dynamics are peak-linked across all active channels and have no external sidechain at this stage.

## Build
GitHub Actions: Build Channel Strip (Windows VST3). The artifact is ChannelStrip-Windows-x64-VST3. Extract the full Channel Strip.vst3 bundle. The existing Channel EQ build remains available separately. The embedded MCP view defaults to the native Strip rack. EQ and STRIP tabs switch between the graph and rack. The square on the left toggles a module; clicking the name opens its parameter page (EQ opens the graph); the right-hand grip reorders modules on release. Drag value fields horizontally or vertically to change parameters, double-click to reset. STRIP returns to the overview. Wide racks show the first parameter inline; narrow racks use the parameter page. The rack/graph choice is saved per plugin instance; the detail page is transient.
