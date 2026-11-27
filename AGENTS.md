# Repository instructions

## Project scope

ESP-AMP connects an ESP-IDF/FreeRTOS maincore to a subcore that can run bare metal. Keep common tasks simple and let applications choose the communication layer they need. Add features to meet concrete use cases. Keep optional features lightweight and account for the RAM, code size, tasks, and runtime work they add to a basic build.

## Design

1. Start with a real use case. Identify the caller and the outcome it needs. Use a small unit test to show who calls what, in what order, and what result the caller observes. Use that sequence to judge which interfaces are needed.
2. Give each operation to the layer that owns its guarantee. Keep business decisions such as retries and recovery policy with the application. Define what success means for the caller, who owns each resource, what happens to work in progress on failure, and what the caller can safely do next. Check the existing implementation and earlier work before adding an abstraction.
3. Give every public API and private helper one responsibility. Choose names that make a call understandable without a comment. Split operations that callers need independently.

## Examples and tests

4. Give each test one observable behavior. Its title should explain the condition and expected outcome on its own. Test contracts at layer boundaries. Keep a multi-step case when the sequence itself exposes the behavior.
5. Build examples around realistic callers and ownership. When comparing two modes, keep the workload the same. Group related setup and explain any required call order. For asynchronous flows, show who waits and what wakes them.
6. Share code and tests across targets with common behavior. Isolate hardware differences at the port boundary. Verify changed behavior with relevant tests, report the test environment and results, and support performance claims with measurements.

## Documentation and review

7. Give each document one audience and a clear purpose. Keep long-lived guidance concise and maintain each fact in one place.

   - User-facing comments and project or component docs explain how to use the software and what callers can rely on. Use concise Doxygen comments for public header declarations and fields. Put longer examples in the guides.
   - Test and CI docs help developers select, run, reproduce, and interpret checks.
   - Issues and MRs keep the investigation, experiments, tradeoffs, and individual run results. When a finding changes how the software should be used or tested, carry the lasting rule into the relevant guide.

8. Keep Markdown paragraphs and list items on one physical line. Preserve intentional breaks, tables, and code blocks. Use `maincore` and `subcore` for ESP-AMP, and upstream terms for upstream projects. Name a chip when a hardware difference or test result requires it.
