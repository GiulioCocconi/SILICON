/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "simulationSession.hpp"

#include <stdexcept>
#include <utility>

#include <core/elaboration.hpp>
#include <core/serialization/component_registry.hpp>

namespace SILICON::simulation {

using namespace SILICON::core;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

Session::Session(std::shared_ptr<Circuit>              sourceCircuit,
                 Simulator::CancellationCheck          isCancelled,
                 const SILICON::core::CircuitResolver* resolver, const ExecutionMode mode)
  : sourceCircuit(std::move(sourceCircuit))
{
  if (!this->sourceCircuit)
    throw std::invalid_argument("Session requires a valid Circuit pointer");

  CircuitElaborator elaborator(ComponentRegistry::instance(), resolver);
  auto              elaborated = elaborator.elaborate(*this->sourceCircuit);
  auto              runtime    = std::move(elaborated.circuit);
  components                   = std::move(elaborated.components);
  rootWireAliases              = std::move(elaborated.rootWireAliases);
  if (mode == ExecutionMode::RunToSettle) {
    for (const auto& [component, vertex] : runtime->getComponentToVertex()) {
      if (component->isAutonomous())
        throw std::invalid_argument(
            "Run to settle cannot simulate autonomous components. Select Continuous.");
    }
  }
  runtimeSimulator =
      std::make_unique<Simulator>(std::move(runtime), 0, nullptr, std::move(isCancelled));
}

Simulator::RunResult Session::run(const uint64_t               duration,
                                  Simulator::CancellationCheck isCancelled)
{
  return runtimeSimulator->run(duration, std::move(isCancelled));
}

Simulator::RunResult Session::runUntilIdle(Simulator::CancellationCheck isCancelled)
{
  return runtimeSimulator->runUntilIdle(std::move(isCancelled));
}

Simulator::RunResult Session::runSlice(const std::optional<uint64_t> duration,
                                       const uint64_t                maxEventBatches,
                                       Simulator::CancellationCheck  isCancelled)
{
  return runtimeSimulator->runSlice(duration, maxEventBatches, std::move(isCancelled));
}

Simulator::RunResult
Session::simulateWaveform(const uint64_t duration, std::span<const Sample> inputSnapshots,
                          std::span<const Simulator::WaveformInputDriver> inputDrivers,
                          Simulator::CancellationCheck                    isCancelled)
{
  if (rootWireAliases.empty())
    return runtimeSimulator->simulateWaveform(duration, inputSnapshots, inputDrivers,
                                              std::move(isCancelled));
  std::vector<Simulator::WaveformInputDriver> resolved(inputDrivers.begin(),
                                                       inputDrivers.end());
  for (auto& driver : resolved)
    driver.bus = runtimeBus(std::move(driver.bus));
  return runtimeSimulator->simulateWaveform(duration, inputSnapshots, resolved,
                                            std::move(isCancelled));
}

Simulator::RunResult Session::setBus(Bus bus, const BusValue& value,
                                     Simulator::CancellationCheck isCancelled)
{
  return runtimeSimulator->setBus(runtimeBus(std::move(bus)), value,
                                  std::move(isCancelled));
}

Simulator::RunResult Session::setBus(Bus bus, const BusValue& value,
                                     const Component_weakPtr&     source,
                                     Simulator::CancellationCheck isCancelled)
{
  return runtimeSimulator->setBus(runtimeBus(std::move(bus)), value, source,
                                  std::move(isCancelled));
}

void Session::setTraceBuses(std::vector<CircuitWriter::NamedBus> buses)
{
  for (auto& [name, bus] : buses)
    bus = runtimeBus(std::move(bus));
  runtimeSimulator->setTraceBuses(std::move(buses));
}

Bus Session::runtimeBus(Bus bus) const
{
  if (!rootWireAliases.empty())
    for (auto& wire : bus)
      if (const auto alias = rootWireAliases.find(wire.get());
          alias != rootWireAliases.end())
        wire = alias->second;
  return bus;
}

void Session::setTraceSink(Simulator::TraceSink sink)
{
  runtimeSimulator->setTraceSink(std::move(sink));
}

void Session::setTracingEnabled(const bool enabled)
{
  runtimeSimulator->setTracingEnabled(enabled);
}

void Session::setLiveTracingEnabled(const bool enabled)
{
  runtimeSimulator->setLiveTracingEnabled(enabled);
}

void Session::setFstTracingEnabled(const bool enabled)
{
  runtimeSimulator->setFstTracingEnabled(enabled);
}

void Session::setFstWriter(std::unique_ptr<CircuitWriter> writer)
{
  runtimeSimulator->setFstWriter(std::move(writer));
}

void Session::enableFstTracing(std::string_view fileName, CircuitWriter::Options options)
{
  runtimeSimulator->enableFstTracing(fileName, std::move(options));
}

std::optional<uint64_t> Session::nextEventTime()
{
  return runtimeSimulator->nextEventTime();
}

uint64_t Session::getCurrentTime() const
{
  return runtimeSimulator->getCurrentTime();
}

const RuntimeComponents& Session::runtimeComponents() const
{
  return components;
}

std::shared_ptr<const Component>
Session::runtimeComponent(const RuntimeComponentId& id) const
{
  const auto found = components.find(id);
  return found == components.end() ? nullptr : found->second.component;
}

std::optional<RuntimeComponentId>
Session::runtimeComponentId(const Component* source) const
{
  const auto vertex = sourceCircuit->getVertexId(source);
  if (!vertex)
    return std::nullopt;
  RuntimeComponentId id{{*vertex}};
  return components.contains(id) ? std::optional(id) : std::nullopt;
}

std::shared_ptr<const Component> Session::runtimeComponent(const Component* source) const
{
  const auto id = runtimeComponentId(source);
  return id ? runtimeComponent(*id) : nullptr;
}

}  // namespace SILICON::simulation
