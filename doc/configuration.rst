.. _section-configuration:

*************
Configuration
*************

This section describes how to configure *Routing Service* *Protobuf
Transformation*.

All configuration is specified in *Routing Service*'s XML configuration file.

.. _section-load-protobuf-plugin:

Load the Protobuf Transformation Plugin
=======================================

*Routing Service* *Protobuf Transformation* must be registered as a *Routing
Service* plugin by using the ``<transformation_plugin>`` tag.

Once the dynamic library and constructor function have been registered,
*Routing Service* will create an instance of the plugin during start-up, and
you can attach it to one or more route ``<output>`` or ``<dds_output>``
elements.

The following snippet demonstrates how to register the plugin in the
``<plugin_library>`` section of *Routing Service*'s XML configuration:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <plugin_library name="MyPlugins">
            <transformation_plugin name="ProtobufTransformation">
                <dll>rtiprotobuftransf</dll>
                <create_function>RTI_TSFM_ProtobufTransformationPlugin_create</create_function>
            </transformation_plugin>
        </plugin_library>
    </dds>

.. warning:: *Routing Service* must be able to find the *Routing Service*
             *Protobuf Transformation* dynamic library
             (``librtiprotobuftransf.so`` on Linux® systems,
             ``librtiprotobuftransf.dylib`` on macOS® systems, or
             ``rtiprotobuftransf.dll`` on Windows® systems) and the *Protocol
             Buffers* runtime library. Make sure to include the library's
             directory in the library search path environment variable
             appropriate for your system (``LD_LIBRARY_PATH`` on Linux systems,
             ``RTI_LD_LIBRARY_PATH`` on macOS systems, or ``PATH`` on Windows
             systems, etc.).

.. _section-register-protobuf-datatypes:

Register Protobuf Envelope & User Data Types
============================================

*Routing Service* *Protobuf Transformation* reads or writes serialized
*Protocol Buffers* bytes inside an envelope *DDS Type*—such as
``RTI::Protobuf::Message``, ``RTI::Sapient::Message``, or
``RTI::Kafka::Message``—whose payload field is a byte sequence or string.

Generate a self-contained binary ``FileDescriptorSet`` from your ``.proto``
schema using ``protoc``:

.. code-block:: sh

    protoc --descriptor_set_out=shape_type.pbdesc --include_imports shape_type.proto

Register both the envelope type and the structured *DDS Type* in the XML
``<types>`` section:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <types>
            <struct name="ShapeType" extensibility="extensible">
                <member name="color" stringMaxLength="128" type="string" key="true"/>
                <member name="x" type="long"/>
                <member name="y" type="long"/>
                <member name="shapesize" type="long"/>
            </struct>
            <module name="RTI">
                <module name="Protobuf">
                    <struct name="MessagePayload" nested="true">
                        <member name="data" sequenceMaxLength="-1" type="byte" />
                    </struct>
                    <struct name="Message">
                        <member name="payload" type="nonBasic" nonBasicTypeName="RTI::Protobuf::MessagePayload" />
                    </struct>
                </module>
            </module>
        </types>
    </dds>

.. _section-protobuf-type-mapping:

Supported Data Types & Type Mapping
-----------------------------------

.. _table-protobuf-type-mapping:

.. list-table:: Protobuf v3 to DDS Type Mapping
    :widths: 35 65
    :header-rows: 1

    * - Protobuf v3 Type
      - DDS Type
    * - ``double``, ``float``
      - ``double`` (``float64``), ``float`` (``float32``)
    * - ``int32``, ``sint32``, ``sfixed32``
      - ``int32`` (``long``), ``int16`` (``short``), ``int8``, ``char``
    * - ``int64``, ``sint64``, ``sfixed64``
      - ``int64`` (``long long``)
    * - ``uint32``, ``fixed32``
      - ``uint32`` (``unsigned long``), ``uint16``, ``uint8``, ``octet``
    * - ``uint64``, ``fixed64``
      - ``uint64`` (``unsigned long long``)
    * - ``bool``
      - ``boolean``
    * - ``string``
      - ``string``
    * - ``bytes``
      - ``sequence<octet>``, ``sequence<char>``, ``octet[N]``, ``char[N]``, or ``string``
    * - ``enum``
      - ``enum`` or ``int32``
    * - ``message``
      - ``struct``
    * - ``oneof <name>``
      - ``union`` member named ``<name>``, or matching optional ``struct`` members
    * - ``repeated T``
      - ``sequence<T>``
    * - ``map<K, V>``
      - ``sequence<MapPair>`` where ``struct MapPair { K key; V value; }``

.. _section-protobuf-qos:

Configure QoS
=============

Envelope types used with *Routing Service* *Protobuf Transformation* contain
"unbounded" sequences.

The following QoS parameters must be configured in order to enable use of
"unbounded" types:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <qos_library name="MyQosLib">
            <qos_profile name="MyQos" is_default_qos="true">
                <datareader_qos>
                    <reader_resource_limits>
                        <dynamically_allocate_fragmented_samples>
                            true
                        </dynamically_allocate_fragmented_samples>
                    </reader_resource_limits>
                    <property>
                        <value>
                            <element>
                                <name>dds.data_reader.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                                <!-- Modify this value according to your preference -->
                                <value>10485760</value>
                            </element>
                        </value>
                    </property>
                </datareader_qos>
                <datawriter_qos>
                    <property>
                        <value>
                            <element>
                                <name>dds.data_writer.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                                <!-- Modify this value according to your preference -->
                                <value>10485760</value>
                            </element>
                        </value>
                    </property>
                </datawriter_qos>
            </qos_profile>
        </qos_library>
    </dds>

.. _section-deserialize-protobuf-to-dds:

Route Data from Protobuf to DDS
===============================

Attach ``<transformation>`` with ``transform_type`` set to ``deserialize`` on a
``<dds_output>`` element to convert incoming *Protocol Buffers* bytes from an
adapter envelope (such as ``RTI::Sapient::Message`` or ``RTI::Kafka::Message``)
into structured *DDS Samples*:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <routing_service>
            <session>
                <route>
                    <input connection="sapient">
                        <registered_type_name>RTI::Sapient::Message</registered_type_name>
                    </input>
                    <dds_output name="dds_out" participant="dds">
                        <registered_type_name>ShapeType</registered_type_name>
                        <transformation plugin_name="MyPlugins::ProtobufTransformation">
                            <input_type_name>RTI::Sapient::Message</input_type_name>
                            <property>
                                <value>
                                    <element>
                                        <name>transform_type</name>
                                        <value>deserialize</value>
                                    </element>
                                    <element>
                                        <name>buffer_member</name>
                                        <value>payload.data</value>
                                    </element>
                                    <element>
                                        <name>descriptor_file</name>
                                        <value>shape_type.pbdesc</value>
                                    </element>
                                </value>
                            </property>
                        </transformation>
                    </dds_output>
                </route>
            </session>
        </routing_service>
    </dds>

.. _section-serialize-dds-to-protobuf:

Route Data from DDS to Protobuf
===============================

Attach ``<transformation>`` with ``transform_type`` set to ``serialize`` on an
``<output>`` element to convert structured *DDS Samples* into *Protocol
Buffers* bytes inside the adapter's envelope message:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <routing_service>
            <session>
                <route>
                    <dds_input name="dds_in" participant="dds">
                        <registered_type_name>ShapeType</registered_type_name>
                    </dds_input>
                    <output connection="sapient">
                        <registered_type_name>RTI::Sapient::Message</registered_type_name>
                        <transformation plugin_name="MyPlugins::ProtobufTransformation">
                            <input_type_name>ShapeType</input_type_name>
                            <property>
                                <value>
                                    <element>
                                        <name>transform_type</name>
                                        <value>serialize</value>
                                    </element>
                                    <element>
                                        <name>buffer_member</name>
                                        <value>payload.data</value>
                                    </element>
                                    <element>
                                        <name>descriptor_file</name>
                                        <value>shape_type.pbdesc</value>
                                    </element>
                                </value>
                            </property>
                        </transformation>
                    </output>
                </route>
            </session>
        </routing_service>
    </dds>

.. _section-protobuf-properties:

Protobuf Transformation Configuration Properties
================================================

This section describes the properties that can be used to configure *Routing
Service* *Protobuf Transformation*.

``<transformation>`` Properties
-------------------------------

.. _table-protobuf-transformation-properties:

.. list-table:: ``<transformation>`` Properties
    :widths: 20 10 20 15 35
    :header-rows: 1

    * - Property
      - Required
      - Default
      - Type
      - Description
    * - ``transform_type``
      - Yes
      - None
      - string
      - Conversion direction: ``serialize`` (DDS to Protobuf) or
        ``deserialize`` (Protobuf to DDS).
    * - ``buffer_member``
      - Yes
      - None
      - string
      - Dot-separated member path on the envelope type holding the encoded
        payload bytes (e.g., ``payload.data``).
    * - ``descriptor_file``
      - Yes
      - None
      - string
      - Path to a binary ``FileDescriptorSet`` file generated by
        ``protoc --descriptor_set_out=... --include_imports``.
    * - ``message_type``
      - No
      - Derived from DDS type
      - string
      - Fully qualified Protobuf message name (e.g., ``pkg.MyMessage``). When
        omitted, ``::`` in the DDS type name is replaced with ``.``.
    * - ``wire_format``
      - No
      - ``binary``
      - string
      - ``binary`` for standard Protocol Buffers binary wire encoding, or
        ``json`` for canonical Proto3 JSON encoding.
