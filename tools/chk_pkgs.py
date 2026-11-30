try:
    import unicorn
    print("unicorn ok")
except Exception as e:
    print("unicorn FAIL:", e)
try:
    import capstone
    print("capstone ok")
except Exception as e:
    print("capstone FAIL:", e)