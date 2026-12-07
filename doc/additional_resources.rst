.. _section-additional-resources:

********************
Additional Resources
********************

This section contains a list of additional resources for *Routing Service*
*Protobuf Transformation*.

.. _section-examples:

Examples
========

Examples are located under ``<Repository root>/examples/shapes-protobuf``. If
you have provided CMake with an installation directory, they will be under
``<CMake Installation directory>/share/rti_gateway_protobuf/examples/shapes-protobuf``.

Companion Transport Adapters
============================

* `RTI Routing Service SAPIENT Adapter <https://github.com/daveseltz-collab/rticonnextdds-gateway-sapient>`_ —
  Pairs ``rtisapientadapter`` (``RTI::Sapient::Message``) with
  ``rtiprotobuftransf`` to bridge UK SAPIENT (BSI Flex 335 v2.0) sensor and
  fusion nodes over TCP with *DDS*.
* `RTI Routing Service Kafka Adapter <https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html>`_ —
  Pairs ``rtikafkaadapter`` (``RTI::Kafka::Message``) with
  ``rtiprotobuftransf`` to bridge *Kafka Topics* encoded in *Protocol Buffers*
  with *DDS*.
