#pragma once

class UiSystem;

// Layout is engine/ui/fps.rml (+ fps.rcss), optional ids fps-value, fps-ms and fps-graph.
void FpsPanelSetVisible(bool visible);
bool FpsPanelIsVisible();
void FpsPanelUpdate(UiSystem& ui);
void FpsPanelShutdown(UiSystem& ui);
