/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2022-2025 Barcelona Supercomputing Center (BSC)
*/

#ifndef TASKITER_NODE_HPP
#define TASKITER_NODE_HPP

#include <cstddef>
#include <cstdint>
#include <variant>

class TaskMetadata;
class ReductionInfo;

// Allows accessing variants through std::visit using sorcery
template<class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
template<class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

class TaskiterNode {
	size_t _vertex;
	size_t _updatedVertex;
	std::variant<TaskMetadata *, ReductionInfo *> _variant;
	size_t _preferredOutVertex;
	bool _preferredOutCrossIteration;
	bool _isControlTask;

	public:
	TaskiterNode(TaskMetadata *taskBase, ReductionInfo *reductionBase) :
		_vertex(0),
		_updatedVertex(0),
		_preferredOutVertex(SIZE_MAX),
		_preferredOutCrossIteration(false),
		_isControlTask(false)
	{
		if (taskBase != nullptr)
			_variant = taskBase;
		else
			_variant = reductionBase;
	};

	template <class Visitor>
	void apply(Visitor &vis)
	{
		std::visit(vis, _variant);
	}

	size_t getVertex() const
	{
		return _vertex;
	}

	size_t getUpdatedVertex() const
	{
		return _updatedVertex;
	}

	virtual void setUpdatedVertex(size_t vertex)
	{
		_updatedVertex = vertex;
	}

	virtual void updateNode()
	{
		_vertex = _updatedVertex;
	}

	virtual void setVertex(size_t vertex)
	{
		_vertex = vertex;
		_updatedVertex = vertex;
	}

	size_t getPreferredOutVertex() const
	{
		return _preferredOutVertex;
	}

	bool getPreferredOutCrossIteration() const
	{
		return _preferredOutCrossIteration;
	}

	void setControlTask(bool isControlTask)
	{
		_isControlTask = isControlTask;
	}

	bool isControlTask() const
	{
		return _isControlTask;
	}

	virtual bool hasCommunication() const
	{
		return false;
	}

	bool canBeGrouped() const
	{
		return !isControlTask() && !hasCommunication();
	}

	void setPreferredOutVertex(size_t preferredOutVertex, bool crossIteration)
	{
		_preferredOutVertex = preferredOutVertex;
		_preferredOutCrossIteration = crossIteration;
	}

	TaskMetadata *getTask() const
	{
		return std::visit(overloaded {
			[](auto) { return (TaskMetadata *) nullptr; },
			[](TaskMetadata *arg) { return arg; }
		}, _variant);
	}

	ReductionInfo *getReductionInfo() const
	{
		return std::visit(overloaded {
			[](auto) { return (ReductionInfo *) nullptr; },
			[](ReductionInfo *arg) { return arg; }
		}, _variant);
	}

	virtual ~TaskiterNode() = default;
};

#endif // TASKITER_NODE_HPP
