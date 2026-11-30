#pragma once

#include "ReaderShortcuts.h"
#include "util/HomeButtonInput.h"

namespace homereadershortcuts {
inline readershortcuts::Action actionFor(HomeButtonAction action) {
  using Action = readershortcuts::Action;
  switch (action) {
    case HomeButtonAction::FileBrowser:
      return Action::FileBrowser;
    case HomeButtonAction::Library:
      return Action::Library;
    case HomeButtonAction::SavedItems:
      return Action::SavedItems;
    case HomeButtonAction::FileTransfer:
      return Action::FileTransfer;
    case HomeButtonAction::ReadingStatistics:
      return Action::ReadingStatistics;
    case HomeButtonAction::PreviousPage:
      return Action::PreviousPage;
    case HomeButtonAction::Screenshot:
      return Action::Screenshot;
    case HomeButtonAction::ToggleNight:
      return Action::ToggleNight;
    case HomeButtonAction::ToggleTouch:
      return Action::ToggleTouch;
    case HomeButtonAction::ToggleTilt:
      return Action::ToggleTilt;
    case HomeButtonAction::Sleep:
      return Action::Sleep;
    case HomeButtonAction::ToggleCompletion:
      return Action::ToggleCompletion;
    case HomeButtonAction::TogglePageGestures:
      return Action::TogglePageGestures;
    case HomeButtonAction::JoinNetwork:
      return Action::JoinNetwork;
    case HomeButtonAction::CreateHotspot:
      return Action::CreateHotspot;
    case HomeButtonAction::CalibreWireless:
      return Action::CalibreWireless;
    case HomeButtonAction::HomeReader:
      return Action::HomeReader;
    case HomeButtonAction::RotateHalfTurn:
      return Action::RotateHalfTurn;
    case HomeButtonAction::CycleAutoTurn:
      return Action::CycleAutoTurn;
    case HomeButtonAction::ToggleGuideDots:
      return Action::ToggleGuideDots;
    case HomeButtonAction::ToggleFocus:
      return Action::ToggleFocus;
    case HomeButtonAction::ToggleHomeButton:
      return Action::ToggleHomeButton;
    case HomeButtonAction::SelectChapter:
      return Action::SelectChapter;
    case HomeButtonAction::CycleFontFamily:
      return Action::CycleFontFamily;
    default:
      // Existing Home actions retain their current owners.
      return Action::Default;
  }
}
}  // namespace homereadershortcuts
