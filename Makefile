PYTHON ?= python3

.PHONY: test demo clean
test:
	$(PYTHON) -m unittest discover -s tests -v
	$(MAKE) -C qnx-demo test
	$(MAKE) -C samples/linux-epoll-server
	$(MAKE) -C samples/qnx-ported-server host

demo:
	./scripts/demo.sh

clean:
	$(MAKE) -C qnx-demo clean
	$(MAKE) -C samples/linux-epoll-server clean
	$(MAKE) -C samples/qnx-ported-server clean
	find . -name __pycache__ -type d -prune -exec rm -rf {} +
