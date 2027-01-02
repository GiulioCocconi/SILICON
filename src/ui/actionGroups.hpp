/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#pragma once

class QAction;

namespace SILICON::ui {

/** Project-wide commands: files, application settings, and the about box. */
struct ProjectActions {
  QAction* newProject        = nullptr;
  QAction* open              = nullptr;
  QAction* save              = nullptr;
  QAction* exportProject     = nullptr;
  QAction* importProjectText = nullptr;
  QAction* exportPdf           = nullptr;
  QAction* exit              = nullptr;
  QAction* settings          = nullptr;
  QAction* about             = nullptr;
  QAction* downloadOssCadSuite = nullptr;
};

/** Commands adding to, or converting, the documents of a project. */
struct DocumentActions {
  QAction* newCircuit      = nullptr;
  QAction* newCodeFile     = nullptr;
  QAction* newArchitecture = nullptr;
  QAction* newBinaryFile   = nullptr;
  QAction* codeConversion  = nullptr;
};

/** Editing and zoom commands of the active editor. */
struct EditActions {
  QAction* undo    = nullptr;
  QAction* redo    = nullptr;
  QAction* cut     = nullptr;
  QAction* copy    = nullptr;
  QAction* paste   = nullptr;
  QAction* remove  = nullptr;
  QAction* find    = nullptr;
  QAction* zoomIn  = nullptr;
  QAction* zoomOut = nullptr;
};

/** Main-window actions driven by the circuit editor. */
struct CircuitActions {
  QAction* selectAll               = nullptr;
  QAction* rotate                  = nullptr;
  QAction* autoPlace               = nullptr;
  QAction* centerView              = nullptr;
  QAction* setNormalMode           = nullptr;
  QAction* setPanMode              = nullptr;
  QAction* setWireCreationMode     = nullptr;
  QAction* setSimulationMode       = nullptr;
  QAction* setComponentPlacingMode = nullptr;
  QAction* cancelInteraction       = nullptr;
  QAction* openComponentCatalog    = nullptr;
  QAction* editSubcircuitShape     = nullptr;
};

/** Main-window actions driven by the architecture subsystem. */
struct ArchitectureActions {
  QAction* build     = nullptr;
  QAction* visualize = nullptr;
};

/** Main-window actions driven by the waveform viewer. */
struct WaveformActions {
  QAction* toggleTrace = nullptr;
};

}  // namespace SILICON::ui
