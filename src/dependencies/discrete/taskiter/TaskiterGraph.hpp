/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2022-2026 Barcelona Supercomputing Center (BSC)
*/

#ifndef TASKITER_GRAPH_HPP
#define TASKITER_GRAPH_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <iterator>
#include <memory>
#include <numeric>

#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/graph_utility.hpp>
#include <boost/graph/graphviz.hpp>
#include <boost/variant.hpp>

#include <nosv.h>

#include "TaskiterDelegationQueue.hpp"
#include "TaskiterNode.hpp"
#include "common/Containers.hpp"
#include "common/ErrorHandler.hpp"
#include "config/ConfigVariable.hpp"
#include "dependencies/DataAccessType.hpp"
#include "dependencies/discrete/CPUDependencyData.hpp"
#include "dependencies/discrete/DataAccess.hpp"
#include "dependencies/discrete/ReductionInfo.hpp"
#include "dependencies/discrete/TaskiterReductionInfo.hpp"
#include "dependencies/discrete/taskiter/TaskGroupMetadata.hpp"
#include "system/SpawnFunction.hpp"
#include "system/TaskFinalization.hpp"
#include "system/InnerParallelism.hpp"
#include "tasks/TaskiterChildMetadata.hpp"
#include "tasks/TaskiterChildLoopMetadata.hpp"
#include "tasks/TaskMetadata.hpp"

// A node of the TaskiterGraph may contain either a Task or a ReductionInfo
typedef TaskiterNode * TaskiterGraphNode;

struct TaskiterGraphEdge {
	TaskiterGraphNode _from;
	TaskiterGraphNode _to;
	bool _crossIterationBoundary;

	TaskiterGraphEdge(TaskiterGraphNode from, TaskiterGraphNode to, bool crossIterationBoundary) :
		_from(from),
		_to(to),
		_crossIterationBoundary(crossIterationBoundary)
	{
	}

	bool operator<(TaskiterGraphEdge const &other) const
	{
		if (_from != other._from)
			return (_from < other._from);

		return (_to < other._to);
	}
};

// This struct stores the needed information for a chain of DataAccesses in a single address
// We store enough to draw the edges between tasks containing an access to this address
struct TaskiterGraphAccessChain {
	typedef Container::vector<TaskiterGraphNode> access_chain_t;
	std::unique_ptr<access_chain_t> _lastChain;
	std::unique_ptr<access_chain_t> _prevChain;
	access_chain_t _firstChain;
	access_chain_t _secondChain;
	access_chain_t _reductionChain;

	TaskiterGraphNode _reductionInfo;

	DataAccessType _lastChainType;
	DataAccessType _prevChainType;
	DataAccessType _firstChainType;
	DataAccessType _secondChainType;

	TaskiterGraphAccessChain() :
		_reductionInfo(nullptr),
		_lastChainType(WRITE_ACCESS_TYPE),
		_prevChainType(WRITE_ACCESS_TYPE),
		_firstChainType(WRITE_ACCESS_TYPE),
		_secondChainType(WRITE_ACCESS_TYPE)
	{
		// Unique ptrs are automatically destructed in ~TaskiterGraphAccessChain()
		_lastChain = std::make_unique<Container::vector<TaskiterGraphNode>>();
		_prevChain = std::make_unique<Container::vector<TaskiterGraphNode>>();
	}
};

// This class represents a set of tasks that contain dependencies between them
class TaskiterGraph {
public:
	typedef void *access_address_t;
	typedef boost::property<boost::vertex_name_t, TaskiterGraphNode> VertexProperty;
	typedef boost::property<boost::edge_name_t, bool> EdgeProperty;

	// This is the actual graph type
	// We have to choose the containers for edges and vertices, as well as the properties
	// that edges and vertices have (which is just stored information in them)
	typedef boost::adjacency_list<
		boost::vecS,           // OutEdgeList
		boost::vecS,           // VertexList
		boost::bidirectionalS, // Directed with access to in_edges
		VertexProperty,        // VertexProperties
		EdgeProperty,          // EdgeProperties
		boost::no_property,    // GraphProperties
		boost::vecS            // EdgeList
		>
		graph_t;

	typedef boost::adjacency_list<
		boost::vecS,           // OutEdgeList
		boost::vecS,           // VertexList
		boost::bidirectionalS, // Directed with access to in_edges
		VertexProperty,        // VertexProperties
		EdgeProperty,          // EdgeProperties
		boost::no_property,    // GraphProperties
		boost::listS            // EdgeList
		>
		graph_list_t;

	typedef graph_t::vertex_descriptor graph_vertex_t;
	typedef TaskiterDelegationQueue::DelegationRequestType DRT;

private:
	size_t _currentUnroll;
	size_t _numTasks;
	size_t _singleStepIterations;
	Container::set<TaskiterNode *> _groups;
	Container::vector<Container::vector<TaskiterNode *>> _tasks;
	Container::vector<TaskiterNode *> _controlTasks;
	Container::vector<TaskiterNode *> _reductions;
	Container::vector<TaskiterGraphEdge> _edges;
	Container::unordered_map<access_address_t, TaskiterGraphAccessChain> _bottomMap;
	TaskiterDelegationQueue _delegationQueue;
	TaskMetadata *_lastControlTask;
	TaskMetadata *_parentTaskiter;

	static const size_t _parallelChunkSize = 32768;

	graph_t _graph;
	graph_t _graphProcessed;

	enum TaskiterProcessingStatus {
		Pending,
		Processing,
		ProcessingDone,
		Processed,
		Cancelled
	};

	std::atomic<TaskiterProcessingStatus> _status;

	class TaskiterLabelWriter {
		public:
		TaskiterLabelWriter(graph_t &g) : g(g) {}
		template <class VertexOrEdge>
		void operator()(std::ostream& out, const VertexOrEdge& v) const {
			boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), g);
			TaskiterGraphNode node = boost::get(nodemap, v);
			TaskMetadata *t = node->getTask();
			if (!t) {
				// Reduction
				out << "[label=\"R-" << v << "\"]";
			} else {
				nanos6_task_info_t *tInfo = TaskMetadata::getTaskInfo(t);
				if (t->isTaskloopSource())
					out << "[label=\"Source\"]";
				else if (tInfo->implementations[0].task_type_label)
					out << "[label=\"" << tInfo->implementations[0].task_type_label << "-" << v << "\"]";
				else
					out << "[label=\"T-" << v << "\"]";
			}
		}
		private:
			graph_t &g;
	};

	static ConfigVariable<bool> _criticalPathTracking;
	static ConfigVariable<bool> _printGraph;
	static ConfigVariable<bool> _numaScheduling;
	static ConfigVariable<bool> _communcationPriority;
	static ConfigVariable<bool> _smartIS;
	static ConfigVariable<bool> _bindTasks;
	static ConfigVariable<bool> _granularityTuning;
	static ConfigVariable<uint64_t> _granularityTuningThreshold;

	// Creates edges from chain to node and inserts them into the graph
	inline void	createEdges(TaskiterGraphNode node, Container::vector<TaskiterGraphNode> &chain)
	{
		EdgeProperty props(false);
		graph_t::out_edge_iterator ei, eend;

		for (TaskiterGraphNode t : chain) {
			boost::add_edge(t->getVertex(), node->getVertex(), props, _graph);
		}
	}

	// Inserts a "control task" for taskiter while. This closes every single access chain
	// and makes the control task depend on it, in order to be executed the last task of every
	// iteration. We create all the corresponding edges as well
	inline void insertControlTask(TaskMetadata *controlTask, bool last)
	{
		TaskiterNode *controlTaskNode = (TaskiterNode *) ((TaskiterChildMetadata *) controlTask);
		// controlTask->increasePredecessors();
		controlTaskNode->setControlTask(true);
		VisitorSetDegree visitor;

		EdgeProperty propsFalse(false);
		VertexProperty propTask(controlTaskNode);

		const graph_vertex_t controlTaskVertex = boost::add_vertex(propTask, _graph);
		controlTaskNode->setVertex(controlTaskVertex);
		_controlTasks.push_back(controlTaskNode);

		// A smart way to do this is:
		// - Pass through every vertex. If the vertex has no out-edges, it means it is a leaf, and then
		// we place a dependency Leaf -> Control task

		for (TaskiterNode *task : _tasks[_currentUnroll]) {
			graph_vertex_t vertex = task->getVertex();

			if (boost::out_degree(vertex, _graph) == 0) {
				// Leaf
				boost::add_edge(vertex, controlTaskVertex, propsFalse, _graph);
				// if (last)
				// 	controlTaskNode->apply(visitor);
			}
		}
	}

	// Closes the taskiter with a control task. This function inserts the control task, closing
	// all chains onto it, and then created the dependency loop where every single root of the graph
	// for the next iteration depends on the control task
	inline void closeLoopWithControl(TaskMetadata *controlTask)
	{
		// If we have an unrolled loop, we will also need to incorporate the proper dependencies
		if (_currentUnroll > 0)
			closeDependencyLoop();

		// At this point, we have n control tasks, each of one depending on tasks from their respective iterations.
		// Now, we have to add cross-iteration edges

		boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), _graphProcessed);
		EdgeProperty propsTrue(true);
		EdgeProperty propsFalse(false);
		VisitorSetDegree visitor;
		const size_t nControl = _controlTasks.size();

		for (size_t it = 0; it < nControl; ++it) {
			graph_vertex_t controlVertex = _controlTasks[it]->getUpdatedVertex();

			for (TaskiterNode *task : _tasks[it]) {
				graph_vertex_t vertex = task->getUpdatedVertex();
				boost::add_edge(controlVertex, vertex, propsTrue, _graphProcessed);
				TaskiterGraphNode node = boost::get(nodemap, vertex);
				// node->apply(visitor);
			}

			// Additionally, the *next* control task depends on the current one, and the first on the last
			if (it+1 < nControl) {
				// There is a next control task
				TaskiterNode *nextControlTask = _controlTasks[it + 1];
				graph_vertex_t nextControlVertex = nextControlTask->getUpdatedVertex();
				boost::add_edge(controlVertex, nextControlVertex, propsFalse, _graphProcessed);
				// nextControlTask->apply(visitor);
			} else if (it > 0) {
				TaskiterNode *nextControlTask = _controlTasks[0];
				graph_vertex_t nextControlVertex = nextControlTask->getUpdatedVertex();
				boost::add_edge(controlVertex, nextControlVertex, propsTrue, _graphProcessed);
				// nextControlTask->apply(visitor);
			}
		}
	}

	inline void closeLeftoverReductionChains()
	{
		for (std::pair<const access_address_t, TaskiterGraphAccessChain> &it : _bottomMap) {
			TaskiterGraphAccessChain &chain = it.second;
			if (chain._reductionInfo != nullptr)
				closeReductionChain(chain);
		}
	}

	// Closes the dependency loop *without* a control task. All "open" dependency chains will be matched to the next
	inline void closeDependencyLoop()
	{
		// Close every dependency chain by simulating that we are registering the first accesses again
		VisitorSetDegreeCrossGroup visitor;
		EdgeProperty prop(true);

		for (std::pair<const access_address_t, TaskiterGraphAccessChain> &it : _bottomMap) {
			TaskiterGraphAccessChain &chain = it.second;

			// If there is no first/second chain, fill them
			if (chain._firstChain.empty()) {
				assert(chain._prevChain->empty());
				assert(!chain._lastChain->empty());
				chain._firstChain = *chain._lastChain;
				chain._firstChainType = chain._lastChainType;
			} else if (chain._secondChain.empty()) {
				assert(!chain._lastChain->empty());
				chain._secondChain = *chain._lastChain;
				chain._secondChainType = chain._lastChainType;
			}

			// The idea is to "simulate" the first accesses being registered again.
			// There is a special case, where the first and last accesses are IN or CONCURRENT (but are equal)
			// In that case, we have to try and match them with the first non-IN and the last non-IN.
			// Note that if chain._secondChain.empty(), the first and last chains are the same, and in the case for
			// IN / CONCURRENT, this means no dependencies.

			if (chain._firstChainType != chain._lastChainType ||
				chain._firstChainType == WRITE_ACCESS_TYPE ||
				chain._firstChainType == READWRITE_ACCESS_TYPE ||
				chain._firstChainType == COMMUTATIVE_ACCESS_TYPE) {
				for (TaskiterGraphNode task : chain._firstChain) {
					for (TaskiterGraphNode from : *(chain._lastChain)) {
						boost::add_edge(from->getUpdatedVertex(), task->getUpdatedVertex(), prop, _graphProcessed);
					}
				}
			} else if (!chain._secondChain.empty()) {
				assert(chain._firstChainType == READ_ACCESS_TYPE || chain._firstChainType == CONCURRENT_ACCESS_TYPE);
				assert(chain._firstChainType == chain._lastChainType);

				// From the last chain to the second one
				for (TaskiterGraphNode task : chain._secondChain) {
					for (TaskiterGraphNode from : *(chain._lastChain)) {
						boost::add_edge(from->getUpdatedVertex(), task->getUpdatedVertex(), prop, _graphProcessed);
					}
				}

				// Now from the previous to the first
				for (TaskiterGraphNode task : chain._firstChain) {
					for (TaskiterGraphNode from : *(chain._prevChain)) {
						boost::add_edge(from->getUpdatedVertex(), task->getUpdatedVertex(), prop, _graphProcessed);
					}
				}
			}
		}
	}

	// Adds a task to a specific dependency chain
	inline void addTaskToChain(TaskiterNode *task, TaskiterGraphAccessChain &chain)
	{
		chain._lastChain->push_back(task);
	}

	// Marks the end of reduction accesses in a grain, placing the relevant edges
	inline void closeReductionChain(TaskiterGraphAccessChain &chain)
	{
		// Reduction combination depends on last chain
		createEdges(chain._reductionInfo, *(chain._lastChain));
		// And on all reduction accesses
		createEdges(chain._reductionInfo, chain._reductionChain);

		EdgeProperty prop(true);

		// What's more, all reduction accesses must depend on last iteration's combination
		for (TaskiterGraphNode &n : chain._reductionChain) {
			// boost::add_edge(_tasksToVertices[chain._reductionInfo], _tasksToVertices[n], prop, _graph);
			_edges.emplace_back(chain._reductionInfo, n, true);
		}

		swapChains(chain);
		chain._reductionChain.clear();
		// chain._lastChain->clear();
		chain._lastChainType = REDUCTION_ACCESS_TYPE;
		chain._lastChain->push_back(chain._reductionInfo);
		chain._reductionInfo = nullptr;
	}

	// Swap the last and previous chains
	inline void swapChains(TaskiterGraphAccessChain &chain)
	{
		std::swap(chain._prevChain, chain._lastChain);
		chain._prevChainType = chain._lastChainType;
		chain._lastChain->clear();

		// If the previous chain was not empty, maybe it was the first or the second
		if (!chain._prevChain->empty()) {
			if (chain._firstChain.empty()) {
				chain._firstChain = *chain._prevChain;
				chain._firstChainType = chain._prevChainType;
			} else if (chain._secondChain.empty()) {
				chain._secondChain = *chain._prevChain;
				chain._secondChainType = chain._prevChainType;
			}
		}
	}

	inline void resetAllNodes()
	{
		const size_t steppedIts = _singleStepIterations;

		forEachParallel([this, steppedIts](TaskMetadata *t) {
			if (t->canBeWokenUp())
				t->increaseWakeUpCount(1);

			t->applyDelayedChanges();

			if (t->getGroup()) {
				t = t->getGroup();
				t->setIterationCount(t->getParent()->getIterationCount() - steppedIts + 1);
			}

			getNodeFromTask(t)->updateNode();
			t->increasePredecessors();
			t->clearOriginalPredecessorCount();
		}, true);

		forEachReductionParallel([](ReductionInfo *r) {
			r->clearOriginalRegisteredAccesses();
			r->reinitialize();
			getNodeFromReduction(r)->updateNode();
		});
	}

	inline void increaseAllPredecessorsParallel()
	{
		forEachParallel([](TaskMetadata *t) {
			if (t->canBeWokenUp())
				t->increaseWakeUpCount(1);

			t->increasePredecessors();
			t->clearOriginalPredecessorCount();
		}, true);

		forEachReductionParallel([](ReductionInfo *r) {
			r->clearOriginalRegisteredAccesses();
			r->reinitialize();
		});
	}

	inline void updatePredecessorCountsForAllEdges(graph_t &graph)
	{
		VisitorSetDegree visitor;
		VisitorSetDegreeCrossGroup crossIterationVisitor;

		// Now, increment for each edge
		size_t totalNumEdges = boost::num_edges(graph);

		InnerParallelism::taskLoop(0, totalNumEdges, _parallelChunkSize,
			[this, visitor, crossIterationVisitor, &graph] (size_t i_start, size_t i_end) {
			graph_t::edge_iterator ei, eend;
			boost::property_map<graph_t, boost::edge_name_t>::type edgemap = boost::get(boost::edge_name_t(), graph);
			boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), graph);

			boost::tie(ei, eend) = boost::edges(graph);
			std::advance(ei, i_start);
			for (size_t i = i_start; i < i_end; ++i) {
				graph_t::edge_descriptor e = *ei;
				graph_vertex_t to = boost::target(e, graph);
				TaskiterGraphNode node = boost::get(nodemap, to);
				bool crossIterationBoundary = boost::get(edgemap, e);

				if (!crossIterationBoundary)
					node->apply(visitor);
				else
					node->apply(crossIterationVisitor);

				ei++;
			}
			}, [](){});
	}

	inline void addDelayedReductionEdges()
	{
		VisitorSetDegreeCrossGroup crossIterationVisitor;
		EdgeProperty prop(true);
		// Now, incorporate delayed edges for closing reductions
		for (TaskiterGraphEdge &edge : _edges) {
			if (edge._from != edge._to) {
				boost::add_edge(edge._from->getUpdatedVertex(), edge._to->getUpdatedVertex(), prop, _graphProcessed);
				// edge._to->apply(crossIterationVisitor);
			}
		}

		_edges.clear();
	}

	inline void cleanupSingleIterationTaskiter()
	{
		forEachParallel([] (TaskMetadata *task) {
			if (task->decreaseRemovalBlockingCount())
				TaskFinalization::disposeTask(task);
		}, true);

		InnerParallelism::taskWait();
	}

	class VisitorSetDegreeCross {
	public:
		void operator()(TaskMetadata *t) const
		{
			t->incrementOriginalPredecessorCount();
		}

		void operator()(ReductionInfo *r) const
		{
			r->incrementOriginalRegisteredAccesses();
		}
	};

	class VisitorSetDegreeCrossGroup {
	public:
		void operator()(TaskMetadata *t) const
		{
			if (t->getGroup() != nullptr)
				t = t->getGroup();
			t->incrementOriginalPredecessorCount();
		}

		void operator()(ReductionInfo *r) const
		{
			r->incrementOriginalRegisteredAccesses();
		}
	};

	class VisitorSetDegree {
	public:
		void operator()(TaskMetadata *t) const
		{
			if (t->getGroup() != nullptr)
				t = t->getGroup();
			t->increasePredecessors();
			t->incrementOriginalPredecessorCount();
		}

		void operator()(ReductionInfo *r) const
		{
			r->incrementRegisteredAccesses();
			r->incrementOriginalRegisteredAccesses();
		}
	};

	template<typename Processor>
	class VisitorApplySuccessor {
		TaskiterGraph *_graph;
		Processor _satisfyTask;
		bool _crossIterationBoundary;
		bool _delayedCancellation;

	public:
		VisitorApplySuccessor(
			TaskiterGraph *graph,
			Processor satisfyTask,
			bool crossIterationBoundary,
			bool delayedCancellation) :
			_graph(graph),
			_satisfyTask(satisfyTask),
			_crossIterationBoundary(crossIterationBoundary),
			_delayedCancellation(delayedCancellation)
		{
		}

		void operator()(TaskMetadata *t) const
		{
			_satisfyTask(t);
		}

		void operator()(ReductionInfo *r) const
		{
			if (r->incrementUnregisteredAccesses()) {
				r->combine();
				r->reinitialize();

				TaskiterNode *n = getNodeFromReduction(r);
				// Release next accesses
				_graph->applySuccessors(n, _crossIterationBoundary, _satisfyTask, _delayedCancellation);
			}
		}
	};

	struct EdgeHash;
	struct EdgeEqual;

	void prioritizeCriticalPath();
	void localitySchedulingMovePages();
	void localitySchedulingMovePagesSimple();
	void immediateSuccessorProcess();
	void communicationPriorityPropagation();
	void granularityTuning();

	TaskGroupMetadata *getEmptyGroupTask(TaskMetadata *parent);
	void graphTransformFront(graph_t &g, TaskMetadata *parent, uint64_t us);
	void graphTransformSequential(graph_t &g, TaskMetadata *parent);

	template <typename Processor>
	inline void applySuccessorsStd(TaskiterGraphNode node,
		bool crossIterationBoundary,
		VisitorApplySuccessor<Processor> &visitor)
	{
		graph_vertex_t vertex = node->getVertex();
		graph_t &graph = isProcessed() ? _graphProcessed : _graph;

		graph_t::out_edge_iterator ei, eend;
		boost::property_map<graph_t, boost::edge_name_t>::type edgemap = boost::get(boost::edge_name_t(), graph);
		boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), graph);

		// Travel through adjacent vertices
		for (boost::tie(ei, eend) = boost::out_edges(vertex, graph); ei != eend; ++ei) {
			graph_t::edge_descriptor e = *ei;
			graph_vertex_t to = boost::target(e, graph);
			TaskiterGraphNode toNode = boost::get(nodemap, to);
			bool edgeCrossIteration = boost::get(edgemap, e);

			if ((crossIterationBoundary || !edgeCrossIteration))
				toNode->apply(visitor);
		}
	}

	template <typename Processor>
	inline void applySuccessorsSmartIS(TaskiterGraphNode node,
		bool crossIterationBoundary,
		VisitorApplySuccessor<Processor> &visitor)
	{
		graph_vertex_t vertex = node->getVertex();
		graph_t &graph = isProcessed() ? _graphProcessed : _graph;

		graph_t::out_edge_iterator ei, eend;
		boost::property_map<graph_t, boost::edge_name_t>::type edgemap = boost::get(boost::edge_name_t(), graph);
		boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), graph);

		// Ask only once for the preferred vertex, since the task calculating IS may still be running
		size_t preferredVertex = node->getPreferredOutVertex();
		size_t preferredOriginal = preferredVertex;

		// Travel through adjacent vertices
		for (boost::tie(ei, eend) = boost::out_edges(vertex, graph); ei != eend; ++ei) {
			graph_t::edge_descriptor e = *ei;
			graph_vertex_t to = boost::target(e, graph);
			TaskiterGraphNode toNode = boost::get(nodemap, to);
			bool edgeCrossIteration = boost::get(edgemap, e);

			if(to != preferredVertex) {
				if ((crossIterationBoundary || !edgeCrossIteration))
					toNode->apply(visitor);
			} else {
				preferredVertex = SIZE_MAX;
			}
		}

		if (preferredOriginal != SIZE_MAX) {
			graph_vertex_t to = (graph_vertex_t) preferredOriginal;
			TaskiterGraphNode toNode = boost::get(nodemap, to);
			bool edgeCrossIteration = node->getPreferredOutCrossIteration();

			if (crossIterationBoundary || !edgeCrossIteration)
				toNode->apply(visitor);
		}
	}

	template <typename Processor>
	inline void applySuccessorsBinding(TaskiterGraphNode node,
		bool crossIterationBoundary,
		VisitorApplySuccessor<Processor> &visitor)
	{
		graph_vertex_t vertex = node->getVertex();
		TaskMetadata *t = node->getTask();
		graph_t &graph = isProcessed() ? _graphProcessed : _graph;

		int preferredExecutionPlace = t ? t->getLastExecutionCore() : -1;

		graph_t::out_edge_iterator ei, eend;
		boost::property_map<graph_t, boost::edge_name_t>::type edgemap = boost::get(boost::edge_name_t(), graph);
		boost::property_map<graph_t, boost::vertex_name_t>::type nodemap = boost::get(boost::vertex_name_t(), graph);

		TaskiterGraphNode bestBind = nullptr;

		// Travel through adjacent vertices
		for (boost::tie(ei, eend) = boost::out_edges(vertex, graph); ei != eend; ++ei) {
			graph_t::edge_descriptor e = *ei;
			graph_vertex_t to = boost::target(e, graph);
			TaskiterGraphNode toNode = boost::get(nodemap, to);
			bool edgeCrossIteration = boost::get(edgemap, e);

			if ((crossIterationBoundary || !edgeCrossIteration)) {
				TaskMetadata *toTask = toNode->getTask();
				if (bestBind == nullptr && toTask && toTask->getLastExecutionCore() == preferredExecutionPlace) {
					bestBind = toNode;
				} else {
					toNode->apply(visitor);
				}
			}
		}

		if (bestBind != nullptr) {
			bestBind->apply(visitor);
		}
	}

	static void spawnLambda(
		std::function<void()> function,
		std::function<void()> completionCallback,
		char const *label,
		bool fromUserCode = false
	);

	// For all tasks, determine the number of prececessors they have. Block the ones with > 0,
	// and schedule the rest
	inline void setTaskDegree()
	{
		if (_lastControlTask == nullptr) {
			// Close the dependency loop normally
			closeDependencyLoop();
		} else {
			// Insert a control dependency
			closeLoopWithControl(_lastControlTask);
		}

		addDelayedReductionEdges();
	}

	inline void launchOneIteration(bool first = true)
	{
		_singleStepIterations++;

		if (first) {
			if (_lastControlTask) {
				insertControlTask(_lastControlTask, true);
			}

			// Prevent task removal while processing
			forEachParallel([](TaskMetadata *t) {
				t->increaseRemovalBlockingCount();
			}, true);
		}

		increaseAllPredecessorsParallel();
		InnerParallelism::taskWait();

		updatePredecessorCountsForAllEdges(_graph);
		InnerParallelism::taskWait();

		submitProcessedGraph();
	}

	inline void submitProcessedGraph()
	{
		// Now, decrease predecessors for every task
		forEachParallel([](TaskMetadata *t) {
			if (t->getGroup())
				t = t->getGroup();

			if (t->decreasePredecessors()) {
				if (int err = nosv_submit(t->getTaskHandle(), NOSV_SUBMIT_UNLOCKED))
					ErrorHandler::fail("nosv_submit failed: ", nosv_get_error_string(err));
			}
		});

		// And for control tasks
		for (TaskiterNode *node : _controlTasks) {
			TaskMetadata *t = node->getTask();
			assert(!t->getGroup());
			if (t->decreasePredecessors()) {
				if (int err = nosv_submit(t->getTaskHandle(), NOSV_SUBMIT_UNLOCKED))
					ErrorHandler::fail("nosv_submit failed: ", nosv_get_error_string(err));
			}
		}

		InnerParallelism::taskWait();
	}

	inline void process()
	{
		_graphProcessed = _graph;

		// Close leftover reduction chains
		closeLeftoverReductionChains();

		if (_printGraph.getValue()) {
			std::ofstream dot("before.dot");
			TaskiterLabelWriter writer(_graphProcessed);
			boost::write_graphviz(dot, _graphProcessed, writer);
		}

		// Then, perform granularity tuning. This step also alters the number of vertices and edges, so it has to be done
		// before the rest of optimizations
		if (_granularityTuning.getValue())
			granularityTuning();

		if (_numaScheduling.getValue())
			localitySchedulingMovePagesSimple();

		// Prioritize tasks in the critical path
		if (_criticalPathTracking.getValue())
			prioritizeCriticalPath();

		// Prioritize communcation tasks
		if (_communcationPriority.getValue())
			communicationPriorityPropagation();
	}

	inline void postProcess()
	{
		if (_smartIS.getValue())
			immediateSuccessorProcess();

		forEachParallel([](TaskMetadata *t) {
			if (t->decreaseRemovalBlockingCount())
				TaskFinalization::disposeTask(t);
		}, true);

		InnerParallelism::taskWait();

		if (_printGraph.getValue()) {
			std::ofstream dot("g.dot");
			boost::write_graphviz(dot, _graphProcessed);
		}

		TaskiterProcessingStatus status = _status.load();
		while (status != Cancelled && !_status.compare_exchange_weak(status, ProcessingDone));

		// Oops, we finished executing while processing
		if (status == Cancelled)
			cancelWhileProcessing();
	}

	inline void cancelWhileProcessing()
	{
		for (TaskiterNode *g : _groups) {
			TaskMetadata *taskToDelete = g->getTask();
			taskToDelete->markAsFinished();
			TaskFinalization::disposeTask(taskToDelete);
		}
	}

	friend class TaskiterDelegationQueue;

	inline void performUnrollInsert(TaskMetadata *controlTask)
	{
		insertControlTask(controlTask, false);

		_tasks.emplace_back();
		_currentUnroll++;
	}

	inline void performTaskRegistration(TaskMetadata *task)
	{
		TaskiterNode *node = getNodeFromTask(task);

		_tasks[_currentUnroll].push_back(node);

		VertexProperty prop(node);
		graph_vertex_t vertex = boost::add_vertex(prop, _graph);
		node->setVertex(vertex);
	}

	// Adds an access to the graph, creating the relevant vertices between tasks
	// This function contains the "meat" of solving dependencies
	inline void performTaskAccessRegistration(TaskMetadata *task, DataAccess *access)
	{
		TaskiterNode *node = getNodeFromTask(task);
		const access_address_t address = access->getAccessRegion().getStartAddress();
		const DataAccessType type = access->getType();

		// Ignore taskloop sources
		if (task->isTaskloopSource())
			return;

		// Find the existing access chain or create a new one and return it
		TaskiterGraphAccessChain &chain = _bottomMap[address];

		// Maybe we can stick with only the "set", would significantly ease up everything

		// We model dependencies similarly to some OpenMP runtimes, which have a simplistic view of the "last task set"
		// Note that this causes a O(n^2) dependency order when following a set of ins with a set of concurrents
		if (type == READ_ACCESS_TYPE || type == CONCURRENT_ACCESS_TYPE) {
			if (chain._reductionInfo) {
				closeReductionChain(chain);
				// Close the reduction
			}

			if (type != chain._lastChainType) {
				swapChains(chain);
				chain._lastChainType = type;
			}

			addTaskToChain(node, chain);
			createEdges(node, *(chain._prevChain));
		} else if (type == WRITE_ACCESS_TYPE || type == READWRITE_ACCESS_TYPE || type == COMMUTATIVE_ACCESS_TYPE) {
			if (chain._reductionInfo) {
				closeReductionChain(chain);
				// Close the reduction
			}

			swapChains(chain);
			chain._lastChainType = WRITE_ACCESS_TYPE;

			// TODO: Handle commutative well
			if (!chain._prevChain->empty()) {
				createEdges(node, *(chain._prevChain));
			}

			addTaskToChain(node, chain);
		} else if (type == REDUCTION_ACCESS_TYPE) {
			ReductionInfo *reductionInfo = access->getReductionInfo();
			assert(reductionInfo != nullptr);

			TaskiterNode *reductionNode = (TaskiterNode *)((TaskiterReductionInfo *) reductionInfo);

			chain._reductionChain.push_back(node);
			if (chain._reductionInfo == nullptr) {
				chain._reductionInfo = reductionNode;
				_reductions.push_back(reductionNode);
				const graph_vertex_t reductionVertex = boost::add_vertex(VertexProperty(reductionNode), _graph);
				reductionNode->setVertex(reductionVertex);
			}

			assert(chain._reductionInfo == reductionNode);
		}
	}

	// Do something for each task in the graph
	// Do not let reference captures of fn get out of scope before this has finished
	template<typename Processor>
	inline void forEachParallel(Processor const &fn, bool includeControl = false) const
	{
		for (size_t j = 0; j < _tasks.size(); ++j) {
			InnerParallelism::taskLoop(0, _tasks[j].size(), _parallelChunkSize, [this, fn, j] (size_t i_start, size_t i_end) {
				for (size_t i = i_start; i < i_end; ++i)
					fn(_tasks[j][i]->getTask());
			}, [](){});
		}

		// This is short, do here
		if (includeControl) {
			for (TaskiterNode * task : _controlTasks)
				fn(task->getTask());
		}
	}

	template<typename Processor>
	inline void forEachReductionParallel(Processor const &fn) const
	{
		InnerParallelism::taskLoop(0, _reductions.size(), _parallelChunkSize, [this, fn] (size_t i_start, size_t i_end) {
			for (size_t i = i_start; i < i_end; ++i)
				fn(_reductions[i]->getReductionInfo());
		}, [](){});
	}

public:
	TaskiterGraph(TaskMetadata *parentTaskiter) :
		_currentUnroll(0),
		_numTasks(0),
		_singleStepIterations(1),
		_status(Pending),
		_delegationQueue(this, parentTaskiter),
		_lastControlTask(nullptr),
		_parentTaskiter(parentTaskiter)
	{
		_tasks.emplace_back();
	}

	inline void applySuccessors(
		TaskMetadata *task,
		bool crossIterationBoundary,
		std::function<void(TaskMetadata *)> satisfyTask,
		bool delayedCancellationMode)
	{
		if (_bindTasks.getValue())
			task->setAffinity(task->getLastExecutionCore(), NOSV_AFFINITY_LEVEL_CPU, NOSV_AFFINITY_TYPE_PREFERRED);

		applySuccessors(getNodeFromTask(task), crossIterationBoundary, satisfyTask, delayedCancellationMode);
	}

	// Applies the function satisfyTask to every successor of node
	// There are two special cases: sometimes we cannot cross the iteration boundary, which implies
	// only satisfying tasks from the current iteration, and in other cases (delayedCancellation)
	// if the task is a control task, it will only satisfy other control tasks. This second case
	// is used when a taskiter while is on its cancellation process
	template <typename Processor>
	inline void applySuccessors(
		TaskiterGraphNode node,
		bool crossIterationBoundary,
		Processor satisfyTask,
		bool delayedCancellationMode)
	{
		VisitorApplySuccessor<Processor> visitor(this, satisfyTask, crossIterationBoundary, delayedCancellationMode);

		if (delayedCancellationMode && node->getTask()) {
			// In this mode, control tasks can only pass satisfiability to other control tasks
			Container::vector<TaskiterNode *>::iterator it = std::find(_controlTasks.begin(), _controlTasks.end(), node);
			if (it != _controlTasks.end()) {
				// Now, we're a control task, so we only satisfy the next control task in the chain
				// Advance one:
				if (++it == _controlTasks.end())
					it = _controlTasks.begin();

				(*it)->apply(visitor);
				return;
			}
		}

		if (_smartIS.getValue())
			applySuccessorsSmartIS(node, crossIterationBoundary, visitor);
		else if (_bindTasks.getValue())
			applySuccessorsBinding(node, crossIterationBoundary, visitor);
		else
			applySuccessorsStd(node, crossIterationBoundary, visitor);
	}

	inline void setLastControlTask(TaskMetadata *controlTask)
	{
		_lastControlTask = controlTask;
	}

	inline void markAsProcessable()
	{
		_status = Processing;
		_delegationQueue.enqueueRequest(DRT::DelegationRequestProcess, nullptr, nullptr);
	}

	inline bool isProcessed() const
	{
		return _status.load(std::memory_order_relaxed) == Processed;
	}

	inline bool isProcessing() const
	{
		TaskiterProcessingStatus status = _status.load(std::memory_order_relaxed);
		return status == Processing || status == ProcessingDone;
	}

	inline bool hasFinishedProcessing() const
	{
		return _status.load(std::memory_order_relaxed) == ProcessingDone;
	}

	inline void executedOneIteration()
	{
		if (hasFinishedProcessing()) {
			_status = Processed;

			TaskMetadata *parent = _parentTaskiter;
			parent->increaseWakeUpCount(_groups.size());
			_numTasks += _groups.size();

			resetAllNodes();
			InnerParallelism::taskWait();

			updatePredecessorCountsForAllEdges(_graphProcessed);
			InnerParallelism::taskWait();

			submitProcessedGraph();
		} else {
			// Keep processing and launch another single step
			this->launchOneIteration(false);
		}
	}

	inline void addTaskAccess(TaskMetadata *task, DataAccess *access)
	{
		_delegationQueue.enqueueRequest(DRT::DelegationRequestAddAccess, task, access);
	}

	// Add a task to the graph as a vertex
	void addTask(TaskMetadata *task)
	{
		_delegationQueue.enqueueRequest(DRT::DelegationRequestAddTask, task, nullptr);
		// We must keep count, since the parent will need to know how many tasks were created in order
		// to change its pending wakeup counter
		_numTasks++;
	}

	inline size_t getNumTasks() const
	{
		return _numTasks;
	}

	// Do something for each task in the graph
	inline void forEach(std::function<void(TaskMetadata *)> fn, bool includeControl = false) const
	{
		for (Container::vector<TaskiterNode *> const &taskVector : _tasks)
			for (TaskiterNode * task : taskVector)
				fn(task->getTask());

		if (includeControl) {
			for (TaskiterNode * task : _controlTasks)
				fn(task->getTask());
		}
	}

	// Inserts a control task but not in the end of a taskiter, but in the middle
	// This happens in unrolled taskiter while loops, which have intermediate control tasks
	inline void insertControlInUnrolledLoop(TaskMetadata *controlTask)
	{
		_delegationQueue.enqueueRequest(DRT::DelegationRequestUnroll, controlTask, nullptr);
	}

	inline size_t getSingleSteppedIterations() const
	{
		return _singleStepIterations;
	}

	inline void notifyFinalizationProcessing()
	{
		// This function is called if we overflow single step iterations, and is meant to notify the processing thread
		// about the event.
		// We synchronize through the _status field.

		TaskiterProcessingStatus oldStatus = _status.load();

		if (oldStatus == Pending) {
			// Single-iteration taskiter
			_delegationQueue.enqueueRequest(DRT::DelegationRequestCancel,
				nullptr, nullptr);
		} else {
			// Cancellation during processing
			while (!_status.compare_exchange_weak(oldStatus, Cancelled));

			assert(oldStatus == Processing || oldStatus == ProcessingDone);

			if (oldStatus == ProcessingDone) {
				cancelWhileProcessing();
			}
		}
	}

	static inline TaskiterNode *getNodeFromReduction(ReductionInfo *r)
	{
		return (TaskiterNode *)((TaskiterReductionInfo *) r);
	}

	static inline TaskiterNode *getNodeFromTask(TaskMetadata *task)
	{
		assert(task);
		TaskiterNode *node;
		if (task->isTaskloop())
			node = static_cast<TaskiterNode *>(static_cast<TaskiterChildLoopMetadata *>(task));
		else if (task->isGroup())
			node = static_cast<TaskiterNode *>(static_cast<TaskGroupMetadata *>(task));
		else
			node = static_cast<TaskiterNode *>(static_cast<TaskiterChildMetadata *>(task));

		return node;
	}

};

#endif // TASKITER_GRAPH_HPP
