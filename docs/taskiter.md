# Taskiter Construct

Given an iterative application with loops presenting an identifiable task directed-acyclic 
graph (DAG) that repeats itself at each iteration, the `taskiter` construct optimizes their 
execution as follows:

1. The first iteration of the loop is executed, and its generated DAG is recorded.
1. The recorded DAG is transformed to generate a directed cyclic task graph (DCTG).
1. The generated DCTG is automatically optimized and utilized to execute the remaining iterations.

More information about the `taskiter` construct and its benefits can be found in its [original paper]()
