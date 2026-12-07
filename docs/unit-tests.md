# Unit tests

The unit tests check the plugin's pure logic, in `src/core` and the Lua readers, without Hyprland: they build without Hyprland's headers and run in a fraction of a second. They use GoogleTest and run through CTest with `just unit`. How they fit with the other tests is in [testing.md](testing.md).

There are 214 tests in 17 files under `tests/unit`. This page lists them by file, with what each one checks. The monitor tests read the fixtures in `tests/fixtures` (see [their README](../tests/fixtures/README.md)).

```sh
just unit                                              # build and run them all
ctest --test-dir build -R 'Selection\.'                # one suite
./build/vdm_unit_tests --gtest_filter='Session.*'       # straight through GoogleTest
```

`ctest --test-dir build -N` prints the exact list CTest runs.

## Contents

| File | Tests | Covers |
|---|---|---|
| [WorkspaceSchemeTest.cpp](#workspaceschemetestcpp) | 4 | Workspace id arithmetic |
| [DesktopModelTest.cpp](#desktopmodeltestcpp) | 40 | Slots, groups, switching, desktop count, create, destroy, spare desktops, previous desktop |
| [DesktopPropertiesTest.cpp](#desktoppropertiestestcpp) | 12 | Per-desktop layout, gaps, decorations, wallpaper |
| [LuaReaderTest.cpp](#luareadertestcpp) | 23 | `vdm.desktops`, `vdm.defaults`, `vdm.desktop`, `vdm.scratchpad` read from Lua |
| [MonitorConfigTest.cpp](#monitorconfigtestcpp) | 14 | `vdm.output` and `vdm.profile`: parsing and validation |
| [IdentityTest.cpp](#identitytestcpp) | 12 | Recognising connected displays; `vdprofile identify` |
| [SelectionTest.cpp](#selectiontestcpp) | 25 | Choosing a profile, extras, forced profile, lid |
| [CaptureTest.cpp](#capturetestcpp) | 10 | `vdprofile capture` |
| [HomesTest.cpp](#homestestcpp) | 5 | Windows going back to their display |
| [GeometryTest.cpp](#geometrytestcpp) | 5 | Floating geometry across outputs |
| [AppRulesTest.cpp](#apprulestestcpp) | 12 | Application rules and `exec` options |
| [CommandsTest.cpp](#commandstestcpp) | 18 | Parsing of `vdctl` in word and JSON form |
| [SessionTest.cpp](#sessiontestcpp) | 12 | Session file, ownership, restoring desktops |
| [PlacesTest.cpp](#placestestcpp) | 5 | Places of windows after a restart |
| [ScratchpadsTest.cpp](#scratchpadstestcpp) | 6 | Per-desktop scratchpads |
| [StickyTest.cpp](#stickytestcpp) | 5 | Sticky windows |
| [SwipeTest.cpp](#swipetestcpp) | 6 | Touchpad swipe recogniser |

## WorkspaceSchemeTest.cpp

| Test | Checks |
|---|---|
| `WorkspaceScheme.IdIsDesktopPlusLaneTimesStride` | The workspace of desktop `d` on lane `L` is `L × stride + d`. |
| `WorkspaceScheme.LanesNeverOverlapWhenStrideExceedsCount` | With `stride` above the number of desktops, the ids of two lanes never collide. |
| `WorkspaceScheme.IdsBeyond32BitsAreRepresentable` | Ids that would not fit in 32 bits are computed without overflow, so validation can refuse them. |
| `WorkspaceScheme.SingleWorkspaceSelectors` | Which user workspace-rule selectors name exactly one numeric id (`3`, `102`), and which do not (`r[1-10]`, `name:`, `special:`, `m[…]`, malformed). |

## DesktopModelTest.cpp

| Test | Checks |
|---|---|
| `NaturalOrder.DigitRunsCompareByValue` | Connector names sort naturally: `DP-2` before `DP-10`. |
| `DesktopModel.SlotsFollowNaturalConnectorOrder` | Without profiles, slots follow the connectors in natural order. |
| `DesktopModel.SlotsBeyondMaxSlotsAreUnmanaged` | Outputs beyond `max_slots` get no lane and are left alone. |
| `DesktopModel.WorkspaceIdsUseLaneTimesStride` | Each slot's workspaces use its lane. |
| `DesktopModel.StaticSlotKeepsOnlyItsFirstWorkspace` | A static slot uses only desktop 1 of its lane. |
| `DesktopModel.ReservedRangeCoversEverySlotLane` | The reserved id range covers every slot lane up to the number of desktops. |
| `DesktopModel.LocateInvertsIds` | A workspace id maps back to its desktop and lane; ids outside the range map to nothing. |
| `DesktopModel.NamesFallBackToNumbers` | A desktop without a configured name is named by its number. |
| `DesktopModel.WorkspaceNamesFollowTheTemplate` | Workspace names expand `{name}`, `{index}` and `{target}` of `name_template`. |
| `DesktopModel.GroupsKeepTheirDesktop` | A group keeps its active desktop when the outputs change; an out-of-range desktop is ignored. |
| `DesktopModel.ShrinkingCountClampsTheActiveDesktop` | A smaller number of desktops moves a group beyond it to the last desktop. |
| `DesktopModel.SlotForConnector` | Finding the slot of a connector, and none for an unmanaged one. |
| `DesktopModelSwitch.TargetGroupPrecedence` | The group to switch: the given group, else the given output's, else the focused output's, else `main`. |
| `DesktopModelSwitch.TargetGroupErrors` | Unknown groups and outputs, static and unmanaged outputs are refused with the right code. |
| `DesktopModelSwitch.NextAndPrevWrap` | `next` and `prev` wrap around with `wrap`. |
| `DesktopModelSwitch.NextAndPrevStopWithoutWrap` | Without `wrap` they stop at the first and last desktop. |
| `DesktopModelSwitch.DesktopNumberMustExist` | Switching to a desktop that does not exist is refused. |
| `DesktopModelSwitch.SlotsOfGroup` | The slots that a group's switch changes. |
| `DesktopModelProfiles.SlotsGroupsAndLanesFromAProfile` | A profile's entries give the slot order, the groups, static slots and output-bound lanes. |
| `DesktopModelProfiles.OnlyMaxSlotsSlotBoundSlotsAreManaged` | Only the first `max_slots` slot-bound outputs are managed; output-bound ones always are. |
| `DesktopModelProfiles.ConfigureKeepsProfileSlots` | A configuration reload keeps the slots the profile gave. |
| `DesktopModelCount.StartsAtMinAndKeepsItsCountAcrossConfigure` | A variable number starts at `min` and survives a reload within the new bounds. |
| `DesktopModelCount.ManagedUpToCountReservedUpToMax` | Workspaces are managed up to the current number and reserved up to `max`. |
| `DesktopModelCount.StartsFromTheDesktopsInUse` | At load, enough desktops to hold the windows already open, within `max` and the lanes. |
| `DesktopModelCreate.NamesAndLimits` | `create` adds a desktop with its configured or given name, and is refused at `max` and with `dynamic`. |
| `DesktopModelCreate.ConfiguredNameTakenAfterRenumbering` | A desktop created after a destroy takes the configured name of its position. |
| `DesktopModelDestroy.PlanMovesEveryLane` | Destroying a desktop plans the moves of every following desktop down by one, on every lane. |
| `DesktopModelDestroy.ActiveDesktopsAndNamesFollowTheWindows` | Groups and names follow their windows to the new numbers. |
| `DesktopModelDestroy.StaticSlotsAreNotRenumbered` | Static slots are left out of the renumbering. |
| `DesktopModelSpare.GrowsToKeepEmptyDesktopsAtTheEnd` | With `dynamic`, using the last empty desktop adds another. |
| `DesktopModelSpare.ShrinksButNeverAShownDesktopNorBelowMin` | Extra empty desktops go, but never one shown on an output nor below `min`. |
| `DesktopModelSpare.NothingWithoutDynamic` | Without `dynamic` nothing grows or shrinks by itself. |
| `DesktopModelSpare.DestroyThatSpareWouldUndo` | A `destroy` that spare desktops would undo at once is refused. |
| `DesktopModelPrevious.EveryChangeRemembersTheDesktopBefore` | Every change of a group's desktop records the previous one. |
| `DesktopModelPrevious.LastGoesBackAndForth` | `switch last` alternates between the two most recent desktops. |
| `DesktopModelPrevious.BackAndForthOnlyWhenConfiguredAndExplicit` | `back_and_forth` acts only when on, and only for an explicit desktop number. |
| `DesktopModelPrevious.FollowsRenumbering` | The previous desktop is renumbered with its windows when a desktop is destroyed. |
| `DesktopModelPrevious.ClearedWhenItsDesktopIsRemovedAtTheEnd` | It is forgotten when its desktop is removed from the end. |
| `DesktopModelSession.RestoresPreviousDesktop` | A session restores each group's previous desktop. |
| `DesktopModelSession.RestoresRuntimeNames` | A session restores the names given at runtime. |

## DesktopPropertiesTest.cpp

| Test | Checks |
|---|---|
| `Gaps.OneToFourValuesAsCssMargins` | Gaps take one to four values, expanded as CSS margins; other forms are refused. |
| `DesktopProperties.OverlayAndResetFieldByField` | Properties overlay one another field by field, and reset drops single fields. |
| `DesktopProperties.Validation` | An empty layout, layout option name or wallpaper, and a negative border, are refused. |
| `DesktopProperties.HomeIsExpandedAtTheStartOnly` | `~` in a wallpaper path is expanded only at the start. |
| `DesktopProperties.JsonHasTheFieldsSet` | The JSON form lists only the fields that are set. |
| `DesktopProperties.RuntimeOverConfiguredOverDefaults` | Runtime values win over `vdm.desktop`, which wins over the `vdm.desktops` defaults. |
| `DesktopsConfig.PropertiesAreValidatedWithTheDesktopRange` | `vdm.desktop` refuses desktops outside `1 … max`. |
| `DesktopModelProperties.ResolvedPerDesktopAndStaticSlotsGetTheDefaults` | Each desktop resolves its own properties; static slots get the defaults only. |
| `DesktopModelProperties.SetAndResetLastUntilConfigure` | Runtime properties last until the next reload. |
| `DesktopModelProperties.DestroyShiftsWhatDesktopsHaveOfTheirOwn` | After a destroy, the following desktops keep their own properties under their new numbers. |
| `DesktopModelProperties.RestoredFromASessionForDesktopsThatExist` | A session restores runtime properties for the desktops that still exist. |
| `DesktopProperties.JsonReadsBackWhatItWrites` | The JSON form reads back to the same properties. |

## LuaReaderTest.cpp

| Test | Checks |
|---|---|
| `LuaReader.EmptyTableGivesDefaults` | `vdm.desktops({})` gives the documented defaults. |
| `LuaReader.ReadsEveryField` | Every field of `vdm.desktops` is read. |
| `LuaReader.SwipeFalseDisablesIt` | `swipe = false` turns the swipe off. |
| `LuaReader.IntegralFloatIsAnInteger` | `4.0` is accepted where an integer is expected. |
| `LuaReader.WrongTypesNameTheField` | A wrong type is reported with the field's name. |
| `LuaReader.UnknownFieldsAreErrors` | Unknown fields are errors. |
| `LuaReader.NotATable` | An argument that is not a table is refused. |
| `LuaReader.BindingMustBeKnown` | `binding` must be `slot` or `output`. |
| `DesktopsConfig.StrideMustExceedCount` | `stride` must be larger than the highest desktop number. |
| `DesktopsConfig.IdsMustFitIn32Bits` | The highest workspace id must fit in a 32-bit integer. |
| `DesktopsConfig.NamesMustBeUniqueAndNotEmpty` | Desktop names must be unique and not empty. |
| `DesktopsConfig.NamesBeyondCountAreIgnored` | Names beyond the maximum are ignored. |
| `DesktopsConfig.CountAndSlotsAtLeastOne` | `count` and `max_slots` are at least 1. |
| `LuaReaderDefaults.EmptyTableGivesDefaults` | `vdm.defaults({})` gives the documented defaults. |
| `LuaReaderDefaults.ReadsEveryField` | Every field of `vdm.defaults` is read. |
| `LuaReaderDefaults.Errors` | Invalid `vdm.defaults` fields are reported. |
| `LuaReader.ReadsAVariableNumberOfDesktops` | `min`, `max` and `dynamic` are read. |
| `LuaReader.ChecksAVariableNumberOfDesktops` | `count` with `min`/`max`, `dynamic` without `max`, `min > max` are refused. |
| `LuaReaderProperties.ReadsEveryField` | Every property field of `vdm.desktop` is read. |
| `LuaReaderProperties.Errors` | Invalid property values are reported with their field. |
| `LuaReader.DesktopsTakeThePropertiesAsDefaults` | Property fields in `vdm.desktops` become the defaults of every desktop. |
| `LuaReaderScratchpad.ReadsItsCommand` | `vdm.scratchpad` reads `exec`. |
| `LuaReaderScratchpad.RefusesWhatItDoesNotKnow` | Unknown fields and wrong types in `vdm.scratchpad` are refused. |

## MonitorConfigTest.cpp

| Test | Checks |
|---|---|
| `Modes.ValidAndInvalid` | `WxH@R`, `WxH`, `preferred`, `highres`, `highrr` are modes; other strings are not. |
| `Positions.Parse` | `XxY` and `auto` positions, and malformed ones. |
| `OutputValidation.OnlyOneLid` | At most one output is declared with `lid = true`. |
| `OutputValidation.Accepted` | Valid `vdm.output` declarations pass. |
| `OutputValidation.Errors` | A name declared twice, EDID fields together with `connector`, no selector, a malformed mode and the like are refused. |
| `OutputValidation.Lanes` | Output lanes are required with `binding = "output"`, unique, at least `max_slots`. |
| `OutputValidation.LanesRecheckedWhenDesktopsComeLater` | Lanes are checked again against a `vdm.desktops` declared after the outputs. |
| `ProfileValidation.Accepted` | Valid profiles pass. |
| `ProfileValidation.Errors` | A name declared twice, no entries, undeclared or repeated outputs, every output disabled and the like are refused. |
| `ProfileValidation.ExtraMirror` | `extra.mirror_of` must name an enabled output of the profile, and is not allowed in the defaults. |
| `OutputReader.ReadsEveryField` | Every field of `vdm.output` is read. |
| `OutputReader.Errors` | Wrong types and unknown fields in `vdm.output` are reported. |
| `ProfileReader.ReadsEntriesInOrder` | Profile entries keep their order, which is the slot order. |
| `ProfileReader.Errors` | Malformed profile entries are reported. |

## IdentityTest.cpp

| Test | Checks |
|---|---|
| `Identity.HomeTwinsToldApartBySerial` | Two identical monitors are told apart by their serials. |
| `Identity.Work` | The work desk fixture: every display recognised. |
| `Identity.MeetingRoomWithAnUnknownProjector` | A display declared by model only is recognised; an unknown projector is not. |
| `Identity.PortsDoNotMatter` | A display declared by EDID is recognised on any port. |
| `Identity.FieldsCompareExactlyAfterTrimming` | EDID fields compare exactly, after trimming spaces. |
| `Identity.MostSpecificDeclarationWins` | A declaration with more matching fields wins over a vaguer one. |
| `Identity.ConnectorBeatsEdid` | A connector declaration wins over an EDID one for the same display. |
| `Identity.TiesGoToTheFirstDeclaredWithAWarning` | Equally specific declarations: the first wins, with a warning. |
| `Identity.TwinsWithoutSerialFirstConnectorWins` | Identical displays without serial: the first connector takes the declaration. |
| `Identity.NaturalOrderForTwins` | That first connector is chosen in natural order. |
| `Identify.EdidLinesRoundTrip` | The `vdprofile identify` lines, pasted back, recognise the same displays. |
| `Identify.EmptyEdidUsesTheConnectorAndQuotesAreEscaped` | A display without EDID data gets a connector selector; quotes are escaped. |

## SelectionTest.cpp

| Test | Checks |
|---|---|
| `Selection.EmbeddedAloneIsExact` | The laptop panel alone selects its profile exactly. |
| `Selection.HomeIsExact` | The home monitors select `home` exactly. |
| `Selection.HomeExtendedIsExact` | Home plus the portable monitor selects `home_extended`. |
| `Selection.HomeWithAGuestMirrorsHome1` | Home plus an unknown display: `home`, the guest mirrors per the profile's `extra`. |
| `Selection.MeetingRoomProjectorMirrorsThePanel` | The meeting room's unknown projector mirrors the panel. |
| `Selection.UnknownDisplayExtendsAlone` | An unknown display next to a known profile is extended. |
| `Selection.KnownExtraKeepsItsOwnSettings` | A declared display used as an extra keeps its declared mode and scale. |
| `Selection.MissingOutputExcludesAProfile` | A profile with a display not connected is not a candidate. |
| `Selection.UnknownOnlyIsFallbackAtOrigin` | Only unknown displays: fallback, starting at the origin. |
| `Selection.TwoUnknownExtendInConnectorOrder` | Two unknown displays are extended in connector order. |
| `Selection.Deterministic` | The same displays in another order give the same selection. |
| `Selection.StaticEntryHasNoGroup` | A static entry belongs to no group. |
| `Extras.PlacementSides` | Extras are placed right, left, above or below the profile's layout. |
| `Extras.SeveralExtrasDoNotOverlap` | Several extras are placed one after the other. |
| `Extras.DisableAndUnknownScale` | Extras can be disabled; `extra.mode` and `extra.scale` apply to unknown displays. |
| `Extras.NeverEveryDisplayOff` | Disabling extras never turns every display off: one stays on, with a warning. |
| `Extras.AutoPositionsFollowThePreviousEntries` | `position = "auto"` places an entry to the right of the previous ones. |
| `Forced.UsedWhenApplicable` | A forced profile is used while its displays are connected, otherwise automatic choice. |
| `LogicalSize.ScaleAndTransform` | Logical sizes account for scale and rotation. |
| `Selection.ApplicableProfilesNeedEveryOutputConnected` | The profiles that can be forced are those with every display connected. |
| `SelectionLid.WorkWithoutThePanelIsExact` | Lid closed at work: the profile without the panel is an exact match. |
| `SelectionLid.HomeStaysHomeAndPortableAloneLosesThePanel` | Lid closed: `home` stays `home`, portable plus panel becomes the portable alone. |
| `SelectionLid.ThePanelAloneStaysOn` | Lid closed with nothing else connected: the panel stays on. |
| `SelectionLid.WithoutALidDeclarationNothingChanges` | Without a `lid = true` output the lid changes nothing. |
| `SelectionLid.ReductionDropsEmptyProfilesAndMirrorsOfThePanel` | Taking the panel out drops profiles left empty and mirrors of the panel. |

## CaptureTest.cpp

| Test | Checks |
|---|---|
| `Capture.ModesAndScalesAsHyprlandUsesThem` | Modes and scales are written as Hyprland expects them (`2560x1440@59.95`, `1.25`). |
| `Capture.SwappedMonitorsReplaceTheProfileAndKeepItsExtra` | Capturing an existing profile with swapped monitors replaces it and keeps its `extra`. |
| `Capture.UnknownDisplayGetsADeclarationWithItsSettings` | An unknown display gets a `vdm.output` line with its current settings. |
| `Capture.NewNamesDoNotClashWithDeclarations` | New declaration names never clash with existing ones. |
| `Capture.SlotsGoFromLeftToRightThenMirrorsThenDisabled` | Entries are ordered left to right, then mirrors, then disabled displays. |
| `Capture.OnlyWhatDiffersFromTheDeclaration` | An entry writes only the settings that differ from the declaration. |
| `Capture.ClosedLidLeavesThePanelOut` | With the lid closed the panel's existing entry is kept as it was. |
| `Capture.GroupsAndStaticOutputsOfTheReplacedProfile` | Groups and static outputs of the replaced profile are kept. |
| `Capture.WarnsAboutAnEarlierExactMatchNoEdidAndTwins` | Warnings for an earlier profile that would win, displays without EDID, twins without serial. |
| `Capture.RoundTripSelectsTheCapturedLayout` | The captured text, read back, selects the captured layout. |

## HomesTest.cpp

| Test | Checks |
|---|---|
| `Homes.RecordKeepsTheFirstHome` | A window merged twice keeps its first display and floating geometry; only its lane changes. |
| `Homes.ForgottenWhenTheWindowLeavesItsLane` | A window moved by hand to another display forgets its home. |
| `Homes.RestoreToTheDesktopTheWindowIsOnNow` | When the display returns, the window goes back on the desktop it is on now. |
| `Homes.AlreadyHomeOrUnmanagedIsDropped` | Windows already home, or now on unmanaged workspaces, are dropped from the book. |
| `DisplayIdentity.DeclarationThenSerialThenConnector` | A display is remembered by declaration name, else make, model and serial, else connector. |

## GeometryTest.cpp

| Test | Checks |
|---|---|
| `Geometry.CarryKeepsRelativePositionAndScales` | A floating window moved to another output keeps its relative position and is scaled. |
| `Geometry.CarryBetweenEqualOutputsOnlyTranslates` | Between outputs of the same size it is only translated. |
| `Geometry.PlaceIsRelativeToTheOutput` | `x`/`y` of a move are relative to the destination output. |
| `Geometry.PlaceKeepsTheWindowInside` | A placed window is kept inside the output. |
| `Geometry.AddressesAreNormalised` | Window addresses with and without `0x` are the same. |

## AppRulesTest.cpp

| Test | Checks |
|---|---|
| `AppRules.ValidRuleHasNoErrors` | A valid rule passes validation. |
| `AppRules.ChecksDesktopSlotOutputAndName` | Desktop range, slot range, undeclared outputs and duplicate names are refused. |
| `AppRules.ResolvesEveryTargetKind` | Slot, output, group and focused-output targets resolve to the right workspace. |
| `AppRules.StaticSlotUsesItsOnlyWorkspace` | A rule targeting a static slot uses its only workspace. |
| `AppRules.MissingTargetFallsBackToTheFirstMainSlot` | A target with no slot now falls back to the first slot of `main`. |
| `AppRules.FocusedOutputNotManagedLeavesItToHyprland` | A focused-output rule on an unmanaged output leaves the window to Hyprland. |
| `AppRules.DescribesTargets` | Targets are described in words for `vdrules` (`slot 2`, `group work`, `focused output`). |
| `AppRuleReader.ReadsEveryField` | Every field of `vdm.app_rule` is read. |
| `AppRuleReader.ReportsMissingAndConflictingFields` | Missing `match` or `desktop`, and several targets together, are reported. |
| `AppRuleReader.StickyRulesHaveNoDesktopTargetOrFollow` | A sticky rule refuses `desktop`, targets and `follow`. |
| `AppRuleReader.ReadsExecOptions` | The options of `vdm.exec` are read and checked. |
| `AppRules.ADesktopNotThereYetFallsBackToTheLastOne` | A rule for a desktop that does not exist yet uses the last one. |

## CommandsTest.cpp

| Test | Checks |
|---|---|
| `Vdctl.SwitchWords` | `switch` with numbers, `next`, `prev`, `last`, `group=` and `output=`. |
| `Vdctl.Lid` | `lid closed\|open\|auto`. |
| `Vdctl.Session` | `session save\|forget`. |
| `Vdctl.Layout` | `layout edit\|cancel`. |
| `Vdctl.DesktopProperties` | `desktop <n\|current> set …` and `reset …`. |
| `Vdctl.MoveWords` | `move` with `window=`, `slot=`, `output=`, `x=`/`y=` and `follow`. |
| `Vdctl.RenameKeepsTheRestOfTheLine` | `rename` takes the rest of the line as the name. |
| `Vdctl.OtherWords` | `profile`, `focus` and `swap`. |
| `Vdctl.WordErrors` | Missing operations, unknown words and malformed options are refused with a message. |
| `Vdctl.JsonForm` | The JSON form of every operation. |
| `Vdctl.JsonErrors` | Malformed JSON, unknown `op` and wrong types are refused. |
| `Vdctl.ExecWords` | `exec` options, `--` and the command as the rest of the line. |
| `Vdctl.ExecErrors` | `exec` without a command or with conflicting targets is refused. |
| `Vdctl.ExecAndApplyRulesJson` | `exec` and `apply_rules` in JSON. |
| `Vdctl.CreateAndDestroy` | `create [name]` and `destroy [n\|current]`. |
| `Vdctl.OkCarriesTheCreatedDesktop` | The answer to `create` carries the new desktop's number. |
| `Vdctl.Sticky` | `sticky on\|off\|toggle [window=…]`. |
| `Vdctl.Scratchpad` | `scratchpad toggle\|move <name> [window=…]`. |

## SessionTest.cpp

| Test | Checks |
|---|---|
| `Session.RoundTrip` | A full session written and read back is unchanged. |
| `Session.EmptySessionRoundTrip` | So is an empty one. |
| `Session.MissingFieldsTakeDefaults` | Missing fields take their defaults; unknown fields are ignored. |
| `Session.RefusesWhatItCannotRead` | Files that are not JSON, of a newer format or with wrong types are refused. |
| `Session.DefaultPath` | The file is in `$XDG_STATE_HOME/hyprland-vdm`, else `~/.local/state/hyprland-vdm`. |
| `Session.WritesAtomicallyAndReadsBack` | The file is replaced atomically, with no temporary file left; a bad file is set aside. |
| `Session.LockPid` | The process id is read from Hyprland's lock file. |
| `Session.InstanceRunning` | Whether the Hyprland instance that wrote the file is still running. |
| `Session.Ownership` | A file of this instance is a reload, of another running instance is left alone, else a restart. |
| `Session.PlanDesktops` | The number, names and groups to restore. |
| `Session.PlanDesktopsWithinBounds` | They are kept within `min`, `max` and a fixed number. |
| `Session.PropertiesAreKeptForDesktopsThatStay` | Runtime properties are restored for desktops that still exist. |

## PlacesTest.cpp

| Test | Checks |
|---|---|
| `Places.TitleFirstThenClassInSavedOrder` | A reopened window takes a place with its class and title first, else its class, in saved order. |
| `Places.RulesClassFirstThenTitles` | The window rules for places are ordered so that the right place matches. |
| `Places.ResolvesOnTheSlotOfItsDisplay` | A place goes to the slot of its display. |
| `Places.DisplayWithoutSlotGoesToMainAway` | A place whose display has no slot goes to `main`'s first slot, and waits for its display. |
| `Places.ExactRegex` | Titles and classes are escaped into exact regular expressions. |

## ScratchpadsTest.cpp

| Test | Checks |
|---|---|
| `Scratchpads.NamesAreShortLowercaseWords` | Names are 1 to 32 characters among `a–z`, `0–9`, `_`, `-`. |
| `Scratchpads.WorkspaceNamesGoBothWays` | `special:vdm-<desktop>-<name>` is built and parsed back. |
| `Scratchpads.ToggleOpensClosesMovesAndLaunches` | Toggle opens, closes, brings over from another output, or runs the command. |
| `Scratchpads.ASwitchClosesOnlyTheLeftDesktopsScratchpadsOfTheGroup` | A switch closes only the scratchpads of the desktop left, on the group's outputs. |
| `Scratchpads.DestroyMergesIntoThePreviousDesktopAndShiftsTheFollowing` | Destroying a desktop merges its scratchpads into the previous desktop's and renumbers the following. |
| `Scratchpads.OpenScratchpadsFollowTheirDesktops` | Open scratchpads follow their desktops' new numbers. |

## StickyTest.cpp

| Test | Checks |
|---|---|
| `Sticky.FloatingWindowsArePinnedOthersMoved` | Floating windows are pinned; tiled, maximised and fullscreen ones are moved. |
| `Sticky.Actions` | `on`, `off` and `toggle`. |
| `Sticky.SwitchChangesTheGroupsManagedSlots` | A switch changes the workspaces of the group's managed slots only. |
| `Sticky.NativeChangesOnlyBetweenDesktopsOfOneLane` | A native workspace change counts only between desktops of the same lane. |
| `Sticky.OnlyMovedWindowsOnAnOldWorkspaceMove` | Only moved (not pinned) sticky windows on a workspace that changed are moved. |

## SwipeTest.cpp

| Test | Checks |
|---|---|
| `Swipe.LeftSwipePastTheDistanceGoesToTheNextDesktop` | A left swipe past `distance` goes to the next desktop. |
| `Swipe.RightSwipeGoesBackAndInvertSwaps` | A right swipe goes back; `invert` swaps the directions. |
| `Swipe.ShortOrCancelledSwipesDoNothing` | Short or cancelled swipes do nothing. |
| `Swipe.OtherFingersOrOutputsAreLeftToHyprland` | Other finger counts and static or unmanaged outputs are left to Hyprland. |
| `Swipe.VerticalSwipesAreGivenBack` | Vertical swipes are handed back to Hyprland. |
| `Swipe.TooShortToDecideIsSwallowed` | A swipe too short to show a direction is swallowed. |
