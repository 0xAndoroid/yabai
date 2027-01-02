TEST_FLAGS = -DTESTS -DPROFILE=1 -F/System/Library/PrivateFrameworks -framework Carbon -framework Cocoa -framework CoreServices -framework CoreVideo -framework IOKit -framework SkyLight

.PHONY: clean build run all asleep

all: run

clean:
	rm -rf ./bin

build: clean
	mkdir -p ./bin
	clang ./src/tests.m -o ./bin/tests $(TEST_FLAGS)

run: build
	./bin/tests

asleep:
	mkdir -p ./bin
	clang ./src/asleep.m -o ./bin/asleep $(TEST_FLAGS)
	./bin/asleep
