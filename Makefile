# Top-level driver: build / test / run all three systems.
SYSTEMS := 01_market_data_handler 02_matching_engine 03_order_gateway

.PHONY: all test run clean
all:
	@for d in $(SYSTEMS); do echo "== build $$d =="; $(MAKE) -C $$d all || exit 1; done

test:
	@for d in $(SYSTEMS); do \
	  echo "================ test $$d ================"; \
	  $(MAKE) -C $$d test || exit 1; \
	done

run:
	@for d in $(SYSTEMS); do \
	  echo "================ run $$d ================"; \
	  $(MAKE) -C $$d run || exit 1; \
	done

clean:
	@for d in $(SYSTEMS); do $(MAKE) -C $$d clean; done
