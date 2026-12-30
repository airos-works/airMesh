BUILD ?= build/native
HEADERS ?= /boot/system/develop/headers
RC ?= rc
XRES ?= xres
STRIP ?= strip
MIMESET ?= mimeset
SOURCES := $(wildcard src/*.cpp src/ble/*.cpp)
OBJECTS := $(patsubst %.cpp,$(BUILD)/%.o,$(SOURCES))
CXXFLAGS += -std=c++17 -O2 -Wall -Wextra -Wno-multichar -Wno-unused-parameter -Wno-missing-field-initializers -Isrc -I$(HEADERS)/private/bluetooth -I$(HEADERS)/private/interface -I$(HEADERS)/private/shared -pthread
$(BUILD)/airMesh: $(OBJECTS) assets/App.rdef assets/Icon.rdef
	$(CXX) $(FLAGS) -Wl,-z,noexecstack -pthread -o $@.new $(OBJECTS) -lbe -ldevice -lnetwork -lbluetooth -lcrypto -llocalestub
	$(STRIP) $@.new
	$(RC) -o $@.rsrc assets/App.rdef assets/Icon.rdef
	$(XRES) -o $@.new $@.rsrc
	$(MIMESET) -f $@.new
	mv $@.new $@

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)

.PHONY: check
check:
	@mkdir -p build
	$(CXX) -std=c++17 -Isrc -Wall -Wextra -Wno-missing-field-initializers $(TEST_FLAGS) tests/Protocol.cpp src/Mesh.cpp src/Gatt.cpp -lcrypto -o build/protocol-tests
	./build/protocol-tests
