BUILD_DIR ?= build

.PHONY: build run test clean

build:
	cmake -B $(BUILD_DIR) -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
	cmake --build $(BUILD_DIR)

run: build
	./$(BUILD_DIR)/gir-demo

test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

clean:
	rm -rf $(BUILD_DIR)
