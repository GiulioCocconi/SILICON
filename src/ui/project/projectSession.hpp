/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <QString>

#include <core/projectCircuitResolver.hpp>
#include <core/projectContext.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/serialization/projectFile.hpp>

namespace SILICON::ui {

/** Project lifetime and persistence state shared by the editor controllers. */
struct ProjectSession {
  QString                                          currentFileName;
  std::optional<SILICON::project::ProjectMetadata> currentProjectMetadata;
  std::optional<SILICON::project::ProjectInfo>     currentProjectInfo;
  std::string                                      activeDocumentPath;

  [[nodiscard]] SILICON::project::ProjectContext& projectContext() noexcept
  {
    return projectState->context;
  }
  [[nodiscard]] const SILICON::project::ProjectContext& projectContext() const noexcept
  {
    return projectState->context;
  }
  [[nodiscard]] const SILICON::project::ProjectCircuitResolver&
  circuitResolver() const noexcept
  {
    return projectState->resolver;
  }
  [[nodiscard]] std::weak_ptr<SILICON::project::ProjectContext>
  projectContextHandle() noexcept
  {
    return std::shared_ptr<SILICON::project::ProjectContext>(projectState,
                                                             &projectState->context);
  }

  /** Swap ownership while preserving the address of each project's context and resolver.
   */
  void swapProjectContext(ProjectSession& other) noexcept
  {
    projectState.swap(other.projectState);
  }

  [[nodiscard]] std::optional<std::string>
  firstCircuitPath(std::string_view excludedPath = {}) const;

private:
  struct ProjectState {
    SILICON::project::ProjectContext         context;
    SILICON::project::ProjectCircuitResolver resolver{
        context, SILICON::core::ComponentRegistry::instance()};
  };

  std::shared_ptr<ProjectState> projectState = std::make_shared<ProjectState>();
};

}  // namespace SILICON::ui
